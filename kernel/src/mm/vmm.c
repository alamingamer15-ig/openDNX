#include "mm/vmm.h"
#include "mm/pmm.h"
#include "cpu/local.h"
#include "arch/x86_64/apic.h"
#include "sync/spinlock.h"

#define PAGE_MASK 0x000ffffffffff000ull
#define PAGE_PRESENT 0x001ull
#define PAGE_WRITABLE 0x002ull
#define PAGE_USER 0x004ull
#define PAGE_LARGE 0x080ull
#define PAGE_NOCACHE 0x010ull
#define PAGE_NX (1ull << 63)
#define PAGE_OWNED (1ull << 9)
#define USER_SHARED_PDPT_ENTRIES 4u
#define DNL_VM_SPACE_DESTROYING 0x80000000u
#define DNL_VM_SPACE_REF_MASK 0x7fffffffu

extern uint64_t page_map_level4[];

static uint64_t *root_table;
static dnl_address_space_t *active_spaces[DNL_MAX_CPUS];
static int nx_enabled;
static dnl_spinlock_t vmm_lock = DNL_SPINLOCK_INITIALIZER;
static volatile uint64_t tlb_sequence;
static volatile uint64_t tlb_ack[DNL_MAX_CPUS];

typedef struct {
    uint64_t *pml4e;
    uint64_t *pdpte;
    uint64_t *pde;
    uint64_t *pte;
} page_walk_t;

static void zero_page(uint64_t physical) {
    volatile uint64_t *words = (volatile uint64_t *)(uintptr_t)physical;
    for (unsigned i = 0; i < 512; ++i)
        words[i] = 0;
}

static int canonical_address(uint64_t address) {
    const uint64_t upper = address >> 48;
    return ((address >> 47) & 1u) ? upper == 0xffffu : upper == 0;
}

static uint64_t read_cr3(void) {
    uint64_t value;
    __asm__ volatile("mov %%cr3, %0" : "=r"(value));
    return value & PAGE_MASK;
}

static int tlb_shootdown(uint64_t root_physical, uint64_t address,
                           int full_flush) {
    if (read_cr3() == root_physical) {
        if (full_flush) {
            __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3"
                             ::: "rax", "memory");
        } else {
            __asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
        }
    }

    const uint64_t mask = cpu_local_online_mask();
    const uint32_t self = cpu_local_current_id();
    uint64_t targets = 0;
    const uint64_t kernel_root = (uint64_t)(uintptr_t)root_table;
    if (root_physical == kernel_root) {
        targets = mask;
    } else {
        for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu) {
            if (!(mask & (1ull << cpu))) continue;
            dnl_address_space_t *active =
                __atomic_load_n(&active_spaces[cpu], __ATOMIC_ACQUIRE);
            if (active && __atomic_load_n(&active->root_physical, __ATOMIC_ACQUIRE) == root_physical)
                targets |= 1ull << cpu;
        }
    }
    if (self < DNL_MAX_CPUS && (targets & (1ull << self))) {
        if (full_flush) {
            __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" ::: "rax", "memory");
        } else {
            __asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
        }
    }
    targets &= ~(1ull << self);
    if (!targets) return 0;
    if (!lapic_is_available())
        return -1;

    uint64_t sequence = __atomic_add_fetch(&tlb_sequence, 1u, __ATOMIC_ACQ_REL);
    if (!sequence)
        sequence = __atomic_add_fetch(&tlb_sequence, 1u, __ATOMIC_ACQ_REL);
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        if (targets & (1ull << cpu))
            __atomic_store_n(&tlb_ack[cpu], 0u, __ATOMIC_RELEASE);

    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu) {
        if (!(targets & (1ull << cpu)))
            continue;
        dnl_cpu_local_t *local = cpu_local_get(cpu);
        if (!local || lapic_send_ipi(local->apic_id, 0xf0u) != 0)
            return -1;
    }

    for (uint32_t spin = 0; spin < 10000000u; ++spin) {
        uint64_t pending = targets;
        for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
            if ((pending & (1ull << cpu)) &&
                __atomic_load_n(&tlb_ack[cpu], __ATOMIC_ACQUIRE) == sequence)
                pending &= ~(1ull << cpu);
        if (!pending)
            return 0;
        __asm__ volatile("pause");
    }
    return -1;
}

void vmm_tlb_shootdown_ipi(void) {
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
    const uint32_t cpu = cpu_local_current_id();
    if (cpu < DNL_MAX_CPUS) {
        const uint64_t sequence =
            __atomic_load_n(&tlb_sequence, __ATOMIC_ACQUIRE);
        __atomic_store_n(&tlb_ack[cpu], sequence, __ATOMIC_RELEASE);
    }
}

static uint64_t *next_table(uint64_t *parent, unsigned index, int create) {
    uint64_t entry = parent[index];
    if (entry & PAGE_PRESENT) {
        if (entry & PAGE_LARGE) {
            if (!create)
                return 0;
            /*
             * Split an existing 2 MiB identity mapping into 4 KiB entries.
             * This lets the module arena replace individual pages without
             * disturbing neighboring identity-mapped physical memory.
             */
            const uint64_t physical_base =
                entry & 0x000fffffffe00000ull;
            const uint64_t inherited_flags = entry &
                (PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER |
                 PAGE_NOCACHE | PAGE_NX);
            const uint64_t table_physical = pmm_alloc_page();
            if (!table_physical)
                return 0;
            zero_page(table_physical);
            uint64_t *table = (uint64_t *)(uintptr_t)table_physical;
            for (unsigned i = 0; i < 512; ++i)
                table[i] = (physical_base +
                    (uint64_t)i * DNL_PAGE_SIZE) | inherited_flags;
            parent[index] = table_physical |
                PAGE_PRESENT | PAGE_WRITABLE |
                (entry & PAGE_USER);
            return table;
        }
        return (uint64_t *)(uintptr_t)(entry & PAGE_MASK);
    }
    if (!create)
        return 0;

    const uint64_t physical = pmm_alloc_page();
    if (!physical)
        return 0;
    zero_page(physical);
    parent[index] = physical | PAGE_PRESENT | PAGE_WRITABLE;
    return (uint64_t *)(uintptr_t)physical;
}

static int walk_page(uint64_t *root, uint64_t address, int create,
                     page_walk_t *walk) {
    if (!root || !canonical_address(address) || !walk)
        return -1;

    const unsigned a = (unsigned)((address >> 39) & 0x1ffu);
    const unsigned b = (unsigned)((address >> 30) & 0x1ffu);
    const unsigned c = (unsigned)((address >> 21) & 0x1ffu);
    const unsigned d = (unsigned)((address >> 12) & 0x1ffu);

    walk->pml4e = &root[a];
    if (!(*walk->pml4e & PAGE_PRESENT)) {
        if (!create)
            return -1;
        if (!next_table(root, a, 1))
            return -1;
    }

    uint64_t *pdpt = next_table(root, a, 0);
    if (!pdpt)
        return -1;
    walk->pdpte = &pdpt[b];
    if (!(*walk->pdpte & PAGE_PRESENT)) {
        if (!create)
            return -1;
        if (!next_table(pdpt, b, 1))
            return -1;
    }

    uint64_t *pd = next_table(pdpt, b, 0);
    if (!pd)
        return -1;
    walk->pde = &pd[c];
    if (!(*walk->pde & PAGE_PRESENT) && !create)
        return -1;

    /* create also splits an existing 2 MiB mapping when requested. */
    uint64_t *pt = next_table(pd, c, create);
    if (!pt)
        return -1;
    walk->pte = &pt[d];
    return 0;
}

static int map_page_root(uint64_t *root, uint64_t root_physical,
                         uint64_t virtual_address, uint64_t physical_address,
                         uint64_t flags, int user_mapping) {
    if (!root || !canonical_address(virtual_address) ||
        (virtual_address & 0xfffu) || (physical_address & 0xfffu) ||
        (physical_address & ~PAGE_MASK) ||
        ((flags & DNL_VM_USER) != 0) != (user_mapping != 0))
        return -1;

    page_walk_t walk;
    if (walk_page(root, virtual_address, 1, &walk) != 0 ||
        (*walk.pte & PAGE_PRESENT))
        return -1;

    if (user_mapping) {
        *walk.pml4e |= PAGE_USER;
        *walk.pdpte |= PAGE_USER;
        *walk.pde |= PAGE_USER;
    }

    uint64_t entry_flags = PAGE_PRESENT;
    if (flags & DNL_VM_WRITABLE)
        entry_flags |= PAGE_WRITABLE;
    if (user_mapping)
        entry_flags |= PAGE_USER;
    if (flags & DNL_VM_NOCACHE)
        entry_flags |= PAGE_NOCACHE;
    if (flags & DNL_VM_OWNED)
        entry_flags |= PAGE_OWNED;
    if (nx_enabled && !(flags & DNL_VM_EXECUTABLE))
        entry_flags |= PAGE_NX;

    *walk.pte = (physical_address & PAGE_MASK) | entry_flags;
    if (tlb_shootdown(root_physical, virtual_address, 0) != 0) {
        *walk.pte = 0;
        return -1;
    }
    return 0;
}

static uint64_t translate_root(uint64_t *root, uint64_t address) {
    if (!root || !canonical_address(address))
        return 0;

    const unsigned a = (unsigned)((address >> 39) & 0x1ffu);
    const unsigned b = (unsigned)((address >> 30) & 0x1ffu);
    const unsigned c = (unsigned)((address >> 21) & 0x1ffu);
    const unsigned d = (unsigned)((address >> 12) & 0x1ffu);

    if (!(root[a] & PAGE_PRESENT))
        return 0;
    uint64_t *pdpt = (uint64_t *)(uintptr_t)(root[a] & PAGE_MASK);
    if (!(pdpt[b] & PAGE_PRESENT))
        return 0;
    if (pdpt[b] & PAGE_LARGE)
        return (pdpt[b] & 0x000fffffc0000000ull) |
               (address & 0x3fffffffull);

    uint64_t *pd = (uint64_t *)(uintptr_t)(pdpt[b] & PAGE_MASK);
    if (!(pd[c] & PAGE_PRESENT))
        return 0;
    if (pd[c] & PAGE_LARGE)
        return (pd[c] & 0x000fffffffe00000ull) |
               (address & 0x1fffffull);

    uint64_t *pt = (uint64_t *)(uintptr_t)(pd[c] & PAGE_MASK);
    if (!(pt[d] & PAGE_PRESENT))
        return 0;
    return (pt[d] & PAGE_MASK) | (address & 0xfffull);
}

static int address_space_get(dnl_address_space_t *space) {
    uint32_t state = __atomic_load_n(&space->reserved, __ATOMIC_ACQUIRE);
    for (;;) {
        if ((state & DNL_VM_SPACE_DESTROYING) ||
            (state & DNL_VM_SPACE_REF_MASK) == DNL_VM_SPACE_REF_MASK)
            return -1;
        if (__atomic_compare_exchange_n(&space->reserved, &state, state + 1u,
                                        0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE))
            return 0;
    }
}

static void address_space_put(dnl_address_space_t *space) {
    if (space)
        __atomic_fetch_sub(&space->reserved, 1u, __ATOMIC_RELEASE);
}

static void activate_kernel_locked(uint32_t cpu) {
    dnl_address_space_t *previous = cpu < DNL_MAX_CPUS
        ? __atomic_load_n(&active_spaces[cpu], __ATOMIC_ACQUIRE) : 0;
    if (root_table) {
        const uint64_t physical = (uint64_t)(uintptr_t)root_table;
        __asm__ volatile("mov %0, %%cr3" : : "r"(physical) : "memory");
    }
    if (cpu < DNL_MAX_CPUS)
        __atomic_store_n(&active_spaces[cpu], 0, __ATOMIC_RELEASE);
    if (previous)
        address_space_put(previous);
}

void vmm_init(void) {
    root_table = page_map_level4;
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        __atomic_store_n(&active_spaces[cpu], 0, __ATOMIC_RELEASE);
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(0xc0000080u));
    (void)high;
    nx_enabled = (low & (1u << 11)) != 0;
}

int vmm_map_page(uint64_t virtual_address, uint64_t physical_address,
                 uint64_t flags) {
    const uint64_t lock_flags = dnl_spin_lock_irqsave(&vmm_lock);
    int result = -1;
    if (!(flags & DNL_VM_USER))
        result = map_page_root(root_table, (uint64_t)(uintptr_t)root_table,
                               virtual_address, physical_address, flags, 0);
    dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
    return result;
}
int vmm_remap_page(uint64_t virtual_address, uint64_t physical_address,
                   uint64_t flags) {
    if (!root_table || (flags & DNL_VM_USER) ||
        (virtual_address & 0xfffu) || (physical_address & 0xfffu) ||
        (physical_address & ~PAGE_MASK) ||
        (flags & ~(DNL_VM_PRESENT | DNL_VM_WRITABLE |
                   DNL_VM_NOCACHE | DNL_VM_EXECUTABLE | DNL_VM_OWNED)))
        return -1;
    const uint64_t lock_flags = dnl_spin_lock_irqsave(&vmm_lock);
    page_walk_t walk;
    if (walk_page(root_table, virtual_address, 1, &walk) != 0) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    const uint64_t old_entry = *walk.pte;
    uint64_t entry = (physical_address & PAGE_MASK) | PAGE_PRESENT;
    if (flags & DNL_VM_WRITABLE) entry |= PAGE_WRITABLE;
    if (flags & DNL_VM_NOCACHE) entry |= PAGE_NOCACHE;
    if (flags & DNL_VM_OWNED) entry |= PAGE_OWNED;
    if (nx_enabled && !(flags & DNL_VM_EXECUTABLE)) entry |= PAGE_NX;
    *walk.pte = entry;
    if (tlb_shootdown((uint64_t)(uintptr_t)root_table,
                      virtual_address, 0) != 0) {
        *walk.pte = old_entry;
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
    return 0;
}

int vmm_unmap_page(uint64_t virtual_address) {
    const uint64_t lock_flags = dnl_spin_lock_irqsave(&vmm_lock);
    if (!root_table || !canonical_address(virtual_address) ||
        (virtual_address & 0xfffu)) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    page_walk_t walk;
    if (walk_page(root_table, virtual_address, 0, &walk) != 0 ||
        !(*walk.pte & PAGE_PRESENT)) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    const uint64_t old_entry = *walk.pte;
    *walk.pte = 0;
    if (tlb_shootdown((uint64_t)(uintptr_t)root_table,
                      virtual_address, 0) != 0) {
        *walk.pte = old_entry;
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
    return 0;
}

int vmm_protect_page(uint64_t virtual_address, uint64_t flags) {
    if ((virtual_address & 0xfffu) ||
        (flags & ~(DNL_VM_PRESENT | DNL_VM_WRITABLE |
                   DNL_VM_NOCACHE | DNL_VM_EXECUTABLE)) ||
        !(flags & DNL_VM_PRESENT))
        return -1;
    const uint64_t lock_flags = dnl_spin_lock_irqsave(&vmm_lock);
    page_walk_t walk;
    if (!root_table ||
        walk_page(root_table, virtual_address, 0, &walk) != 0 ||
        !(*walk.pte & PAGE_PRESENT)) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    uint64_t entry = *walk.pte;
    entry &= ~(PAGE_WRITABLE | PAGE_NOCACHE | PAGE_NX);
    if (flags & DNL_VM_WRITABLE)
        entry |= PAGE_WRITABLE;
    if (flags & DNL_VM_NOCACHE)
        entry |= PAGE_NOCACHE;
    if (nx_enabled && !(flags & DNL_VM_EXECUTABLE))
        entry |= PAGE_NX;
    *walk.pte = entry;
    const int result = tlb_shootdown((uint64_t)(uintptr_t)root_table,
                                     virtual_address, 0);
    dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
    return result;
}

uint64_t vmm_translate(uint64_t virtual_address) {
    const uint64_t flags = dnl_spin_lock_irqsave(&vmm_lock);
    const uint64_t result = translate_root(root_table, virtual_address);
    dnl_spin_unlock_irqrestore(&vmm_lock, flags);
    return result;
}

int vmm_address_space_create(dnl_address_space_t *space) {
    if (!space)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&vmm_lock);
    __atomic_store_n(&space->root_physical, 0u, __ATOMIC_RELEASE);
    space->region_count = 0;
    __atomic_store_n(&space->reserved, 0u, __ATOMIC_RELEASE);
    if (!root_table || !(root_table[0] & PAGE_PRESENT)) {
        dnl_spin_unlock_irqrestore(&vmm_lock, flags);
        return -1;
    }
    const uint64_t root_physical = pmm_alloc_page();
    if (!root_physical) {
        dnl_spin_unlock_irqrestore(&vmm_lock, flags);
        return -1;
    }
    const uint64_t pdpt_physical = pmm_alloc_page();
    if (!pdpt_physical) {
        (void)pmm_free_page(root_physical);
        dnl_spin_unlock_irqrestore(&vmm_lock, flags);
        return -1;
    }
    zero_page(root_physical);
    zero_page(pdpt_physical);
    uint64_t *new_root = (uint64_t *)(uintptr_t)root_physical;
    uint64_t *new_pdpt = (uint64_t *)(uintptr_t)pdpt_physical;
    uint64_t *kernel_pdpt =
        (uint64_t *)(uintptr_t)(root_table[0] & PAGE_MASK);
    for (unsigned i = 0; i < USER_SHARED_PDPT_ENTRIES; ++i)
        new_pdpt[i] = kernel_pdpt[i];
    new_root[0] = pdpt_physical | PAGE_PRESENT | PAGE_WRITABLE;
    for (unsigned i = 256; i < 512; ++i)
        new_root[i] = root_table[i];
    __atomic_store_n(&space->root_physical, root_physical, __ATOMIC_RELEASE);
    dnl_spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_address_space_add_region(dnl_address_space_t *space,
                                 uint64_t start, uint64_t length,
                                 uint64_t flags) {
    if (!space || (__atomic_load_n(&space->reserved, __ATOMIC_ACQUIRE) & DNL_VM_SPACE_DESTROYING) || !length ||
        (start & (DNL_PAGE_SIZE - 1u)) ||
        (length & (DNL_PAGE_SIZE - 1u)) ||
        start < DNL_USER_VIRTUAL_BASE ||
        start >= DNL_USER_VIRTUAL_LIMIT ||
        length > UINT64_MAX - start ||
        start + length > DNL_USER_VIRTUAL_LIMIT ||
        !(flags & DNL_VM_USER) || !(flags & DNL_VM_DEMAND_ZERO))
        return -1;
    const uint64_t lock_flags = dnl_spin_lock_irqsave(&vmm_lock);
    if (!__atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE) ||
        (__atomic_load_n(&space->reserved, __ATOMIC_ACQUIRE) & DNL_VM_SPACE_DESTROYING)) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    if (space->region_count >= DNL_VM_MAX_REGIONS) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    const uint64_t end = start + length;
    for (uint32_t i = 0; i < space->region_count; ++i) {
        const dnl_vm_region_t *region = &space->regions[i];
        if (start < region->end && end > region->start) {
            dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
            return -1;
        }
    }
    dnl_vm_region_t *region = &space->regions[space->region_count++];
    region->start = start;
    region->end = end;
    region->flags = flags;
    dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
    return 0;
}

int vmm_handle_page_fault(uint64_t address, uint64_t error_code, int from_user) {
    const uint32_t cpu = cpu_local_current_id();
    if (cpu >= DNL_MAX_CPUS || !from_user ||
        !(error_code & 0x04u) || (error_code & 0x01u) ||
        (error_code & 0x08u) || address < DNL_USER_VIRTUAL_BASE ||
        address >= DNL_USER_VIRTUAL_LIMIT)
        return -1;
    /* A page-fault gate clears IF; allow TLB IPIs while waiting for the VMM lock. */
    __asm__ volatile("sti" ::: "memory");
    const uint64_t lock_flags = dnl_spin_lock_irqsave(&vmm_lock);
    /*
     * Read the current CPU's address space only after taking vmm_lock.
     * A fault handler can be preempted while waiting for this lock and its
     * task may resume on another CPU; a pre-lock CPU/space snapshot is stale
     * after such migration.
     */
    dnl_address_space_t *active_space =
        __atomic_load_n(&active_spaces[cpu_local_current_id()], __ATOMIC_ACQUIRE);
    if (!active_space ||
        !__atomic_load_n(&active_space->root_physical, __ATOMIC_ACQUIRE) ||
        (__atomic_load_n(&active_space->reserved, __ATOMIC_ACQUIRE) & DNL_VM_SPACE_DESTROYING)) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -2;
    }
    const dnl_vm_region_t *region = 0;
    for (uint32_t i = 0; i < active_space->region_count; ++i) {
        const dnl_vm_region_t *candidate = &active_space->regions[i];
        if (address >= candidate->start && address < candidate->end) {
            region = candidate;
            break;
        }
    }
    if (!region || !(region->flags & DNL_VM_DEMAND_ZERO) ||
        ((error_code & 0x02u) && !(region->flags & DNL_VM_WRITABLE)) ||
        ((error_code & 0x10u) && !(region->flags & DNL_VM_EXECUTABLE))) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -3;
    }
    const uint64_t page_address = address & ~(DNL_PAGE_SIZE - 1u);
    const uint64_t active_root =
        __atomic_load_n(&active_space->root_physical, __ATOMIC_ACQUIRE);
    uint64_t *root = (uint64_t *)(uintptr_t)active_root;

    /*
     * Another CPU may have resolved the same demand-zero fault while this
     * CPU waited for vmm_lock. Accept the winner's mapping instead of
     * treating the duplicate fault as a fatal mapping collision.
     */
    page_walk_t existing;
    if (walk_page(root, page_address, 0, &existing) == 0 &&
        (*existing.pte & PAGE_PRESENT)) {
        const uint64_t entry = *existing.pte;
        const int writable = (entry & PAGE_WRITABLE) != 0;
        const int executable = !nx_enabled || !(entry & PAGE_NX);
        const int permitted = (entry & PAGE_USER) &&
            (!(error_code & 0x02u) || writable) &&
            (!(error_code & 0x10u) || executable);
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return permitted ? 0 : -4;
    }

    const uint64_t physical = pmm_alloc_page();
    if (!physical) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -5;
    }
    zero_page(physical);
    uint64_t map_flags = DNL_VM_PRESENT | DNL_VM_USER | DNL_VM_OWNED;
    map_flags |= region->flags &
        (DNL_VM_WRITABLE | DNL_VM_EXECUTABLE | DNL_VM_NOCACHE);
    if (map_page_root(root, active_root, page_address,
                      physical, map_flags, 1) != 0) {
        (void)pmm_free_page(physical);
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -6;
    }
    dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
    return 0;
}

int vmm_debug_current_space(uintptr_t *space_pointer,
                            uint64_t *root_physical) {
    const uint32_t cpu = cpu_local_current_id();
    if (cpu >= DNL_MAX_CPUS) return -1;
    dnl_address_space_t *space =
        __atomic_load_n(&active_spaces[cpu], __ATOMIC_ACQUIRE);
    if (space_pointer) *space_pointer = (uintptr_t)space;
    if (root_physical)
        *root_physical = space
            ? __atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE) : 0;
    return 0;
}

static int table_empty(const uint64_t *table) {
    for (unsigned i = 0; i < 512; ++i)
        if (table[i] & PAGE_PRESENT)
            return 0;
    return 1;
}

int vmm_address_space_unmap_page(dnl_address_space_t *space,
                                 uint64_t virtual_address) {
    if (!space ||
        virtual_address < DNL_USER_VIRTUAL_BASE ||
        virtual_address >= DNL_USER_VIRTUAL_LIMIT ||
        (virtual_address & 0xfffu))
        return -1;
    const uint64_t lock_flags = dnl_spin_lock_irqsave(&vmm_lock);
    if (!__atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE) || (__atomic_load_n(&space->reserved, __ATOMIC_ACQUIRE) & DNL_VM_SPACE_DESTROYING)) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    const uint64_t root_physical = __atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE);
    uint64_t *root = (uint64_t *)(uintptr_t)root_physical;
    page_walk_t walk;
    if (walk_page(root, virtual_address, 0, &walk) != 0 ||
        !(*walk.pte & PAGE_PRESENT) || !(*walk.pte & PAGE_USER)) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    const uint64_t old_entry = *walk.pte;
    *walk.pte = 0;
    if (tlb_shootdown(root_physical, virtual_address, 0) != 0) {
        *walk.pte = old_entry;
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    if (old_entry & PAGE_OWNED)
        (void)pmm_free_page(old_entry & PAGE_MASK);
    uint64_t *pt = (uint64_t *)(uintptr_t)(*walk.pde & PAGE_MASK);
    uint64_t *pd = (uint64_t *)(uintptr_t)(*walk.pdpte & PAGE_MASK);
    if (table_empty(pt)) {
        (void)pmm_free_page((uint64_t)(uintptr_t)pt);
        *walk.pde = 0;
        if (table_empty(pd)) {
            (void)pmm_free_page((uint64_t)(uintptr_t)pd);
            *walk.pdpte = 0;
        }
    }
    dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
    return 0;
}

int vmm_address_space_map_page(dnl_address_space_t *space,
                               uint64_t virtual_address,
                               uint64_t physical_address, uint64_t flags) {
    if (!space || !__atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE) || (__atomic_load_n(&space->reserved, __ATOMIC_ACQUIRE) & DNL_VM_SPACE_DESTROYING) ||
        virtual_address < DNL_USER_VIRTUAL_BASE ||
        virtual_address >= DNL_USER_VIRTUAL_LIMIT ||
        !(flags & DNL_VM_USER))
        return -1;
    const uint64_t lock_flags = dnl_spin_lock_irqsave(&vmm_lock);
    if (!__atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE) || (__atomic_load_n(&space->reserved, __ATOMIC_ACQUIRE) & DNL_VM_SPACE_DESTROYING)) {
        dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
        return -1;
    }
    const uint64_t root_physical = __atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE);
    uint64_t *root = (uint64_t *)(uintptr_t)root_physical;
    const int result = map_page_root(root, root_physical,
                                     virtual_address, physical_address,
                                     flags, 1);
    dnl_spin_unlock_irqrestore(&vmm_lock, lock_flags);
    return result;
}

uint64_t vmm_address_space_translate(const dnl_address_space_t *space,
                                     uint64_t virtual_address) {
    const uint64_t flags = dnl_spin_lock_irqsave(&vmm_lock);
    const uint64_t result = (!space || !__atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE) ||
        (__atomic_load_n(&space->reserved, __ATOMIC_ACQUIRE) & DNL_VM_SPACE_DESTROYING)) ? 0 :
        translate_root((uint64_t *)(uintptr_t)__atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE),
                       virtual_address);
    dnl_spin_unlock_irqrestore(&vmm_lock, flags);
    return result;
}

int vmm_user_range_valid(const dnl_address_space_t *space,
                         uint64_t address, uint64_t length, int write) {
    if (!space || !length ||
        address < DNL_USER_VIRTUAL_BASE ||
        address >= DNL_USER_VIRTUAL_LIMIT ||
        length > UINT64_MAX - address)
        return -1;
    const uint64_t end = address + length - 1u;
    if (end >= DNL_USER_VIRTUAL_LIMIT || !canonical_address(end))
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&vmm_lock);
    if (!__atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE) || (__atomic_load_n(&space->reserved, __ATOMIC_ACQUIRE) & DNL_VM_SPACE_DESTROYING)) {
        dnl_spin_unlock_irqrestore(&vmm_lock, flags);
        return -1;
    }
    uint64_t current = address & ~0xfffull;
    const uint64_t last = end & ~0xfffull;
    const uint64_t root_physical = __atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE);
    uint64_t *root = (uint64_t *)(uintptr_t)root_physical;
    int result = 0;
    for (;;) {
        page_walk_t walk;
        if (walk_page(root, current, 0, &walk) != 0 ||
            !(*walk.pte & PAGE_PRESENT) ||
            !(*walk.pml4e & PAGE_USER) || !(*walk.pdpte & PAGE_USER) ||
            !(*walk.pde & PAGE_USER) || !(*walk.pte & PAGE_USER)) {
            result = -1;
            break;
        }
        if (write && (!(*walk.pml4e & PAGE_WRITABLE) ||
                      !(*walk.pdpte & PAGE_WRITABLE) ||
                      !(*walk.pde & PAGE_WRITABLE) ||
                      !(*walk.pte & PAGE_WRITABLE))) {
            result = -1;
            break;
        }
        if (current == last)
            break;
        current += DNL_PAGE_SIZE;
    }
    dnl_spin_unlock_irqrestore(&vmm_lock, flags);
    return result;
}

int vmm_address_space_activate(const dnl_address_space_t *constant_space) {
    if (!constant_space)
        return -1;
    const uint32_t cpu = cpu_local_current_id();
    if (cpu >= DNL_MAX_CPUS)
        return -1;

    dnl_address_space_t *space = (dnl_address_space_t *)constant_space;
    if (address_space_get(space) != 0)
        return -1;
    const uint64_t physical =
        __atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE);
    if (!physical) {
        address_space_put(space);
        return -1;
    }

    dnl_address_space_t *previous =
        __atomic_load_n(&active_spaces[cpu], __ATOMIC_ACQUIRE);
    __asm__ volatile("mov %0, %%cr3" : : "r"(physical) : "memory");
    __atomic_store_n(&active_spaces[cpu], space, __ATOMIC_RELEASE);
    if (previous)
        address_space_put(previous);
    return 0;
}

void vmm_activate_kernel(void) {
    activate_kernel_locked(cpu_local_current_id());
}




int vmm_address_space_clone(const dnl_address_space_t *source,
                            dnl_address_space_t *destination) {
    if (!source || !destination || source == destination ||
        !__atomic_load_n(&source->root_physical, __ATOMIC_ACQUIRE))
        return -1;
    if (vmm_address_space_create(destination) != 0)
        return -1;
    for (uint32_t i = 0; i < source->region_count; ++i) {
        const dnl_vm_region_t *r = &source->regions[i];
        if (vmm_address_space_add_region(destination, r->start,
                r->end - r->start, r->flags) != 0) {
            vmm_address_space_destroy(destination);
            return -1;
        }
    }
    const uint64_t source_root_physical =
        __atomic_load_n(&source->root_physical, __ATOMIC_ACQUIRE);
    const uint64_t destination_root_physical =
        __atomic_load_n(&destination->root_physical, __ATOMIC_ACQUIRE);
    uint64_t *source_root = (uint64_t *)(uintptr_t)source_root_physical;
    uint64_t *source_pdpt =
        (uint64_t *)(uintptr_t)(source_root[0] & PAGE_MASK);
    for (uint32_t i = USER_SHARED_PDPT_ENTRIES; i < 512; ++i) {
        if (!(source_pdpt[i] & PAGE_PRESENT)) continue;
        if (source_pdpt[i] & PAGE_LARGE) {
            vmm_address_space_destroy(destination);
            return -1;
        }
        uint64_t *pd = (uint64_t *)(uintptr_t)(source_pdpt[i] & PAGE_MASK);
        for (uint32_t j = 0; j < 512; ++j) {
            if (!(pd[j] & PAGE_PRESENT)) continue;
            if (pd[j] & PAGE_LARGE) {
                vmm_address_space_destroy(destination);
                return -1;
            }
            uint64_t *pt = (uint64_t *)(uintptr_t)(pd[j] & PAGE_MASK);
            for (uint32_t k = 0; k < 512; ++k) {
                const uint64_t entry = pt[k];
                if ((entry & (PAGE_PRESENT | PAGE_USER)) !=
                    (PAGE_PRESENT | PAGE_USER))
                    continue;
                const uint64_t virtual_address =
                    ((uint64_t)i << 30) | ((uint64_t)j << 21) |
                    ((uint64_t)k << 12);
                if (virtual_address < DNL_USER_VIRTUAL_BASE ||
                    virtual_address >= DNL_USER_VIRTUAL_LIMIT)
                    continue;
                const uint64_t physical = pmm_alloc_page();
                if (!physical) {
                    vmm_address_space_destroy(destination);
                    return -1;
                }
                volatile uint64_t *to = (volatile uint64_t *)(uintptr_t)physical;
                volatile const uint64_t *from =
                    (volatile const uint64_t *)(uintptr_t)(entry & PAGE_MASK);
                for (uint32_t word = 0; word < 512; ++word)
                    to[word] = from[word];
                uint64_t flags = DNL_VM_PRESENT | DNL_VM_USER | DNL_VM_OWNED;
                if (entry & PAGE_WRITABLE) flags |= DNL_VM_WRITABLE;
                if (entry & PAGE_NOCACHE) flags |= DNL_VM_NOCACHE;
                if (!nx_enabled || !(entry & PAGE_NX)) flags |= DNL_VM_EXECUTABLE;
                if (map_page_root((uint64_t *)(uintptr_t)destination_root_physical,
                        destination_root_physical, virtual_address, physical,
                        flags, 1) != 0) {
                    (void)pmm_free_page(physical);
                    vmm_address_space_destroy(destination);
                    return -1;
                }
            }
        }
    }
    return 0;
}

int vmm_address_space_protect_page(dnl_address_space_t *space, uint64_t va, uint64_t flags) {
    if (!space || (va & 0xfffu) || va < DNL_USER_VIRTUAL_BASE ||
        va >= DNL_USER_VIRTUAL_LIMIT ||
        (flags & ~(DNL_VM_PRESENT|DNL_VM_USER|DNL_VM_WRITABLE|DNL_VM_NOCACHE|DNL_VM_EXECUTABLE)) ||
        !(flags & DNL_VM_PRESENT) || !(flags & DNL_VM_USER)) return -1;
    uint64_t lf=dnl_spin_lock_irqsave(&vmm_lock);
    uint64_t rp=__atomic_load_n(&space->root_physical,__ATOMIC_ACQUIRE);
    if(!rp || (__atomic_load_n(&space->reserved,__ATOMIC_ACQUIRE)&DNL_VM_SPACE_DESTROYING)){
        dnl_spin_unlock_irqrestore(&vmm_lock,lf); return -1;
    }
    page_walk_t w;
    if(walk_page((uint64_t *)(uintptr_t)rp,va,0,&w)!=0 ||
       !(*w.pte&PAGE_PRESENT) || !(*w.pte&PAGE_USER)){
        dnl_spin_unlock_irqrestore(&vmm_lock,lf); return -1;
    }
    uint64_t e=*w.pte;
    e &= ~(PAGE_WRITABLE|PAGE_NOCACHE|PAGE_NX);
    if(flags&DNL_VM_WRITABLE)e|=PAGE_WRITABLE;
    if(flags&DNL_VM_NOCACHE)e|=PAGE_NOCACHE;
    if(nx_enabled && !(flags&DNL_VM_EXECUTABLE))e|=PAGE_NX;
    *w.pte=e;
    int rc=tlb_shootdown(rp,va,0);
    dnl_spin_unlock_irqrestore(&vmm_lock,lf);
    return rc;
}

int vmm_address_space_remove_region(dnl_address_space_t *space,uint64_t start,uint64_t length){
    if(!space||!length||(start&0xfffu)||(length&0xfffu)||start<DNL_USER_VIRTUAL_BASE||
       length>UINT64_MAX-start||start+length>DNL_USER_VIRTUAL_LIMIT)return -1;
    uint64_t end=start+length; dnl_vm_region_t old={0}; uint32_t ix=DNL_VM_MAX_REGIONS;
    uint64_t lf=dnl_spin_lock_irqsave(&vmm_lock);
    for(uint32_t i=0;i<space->region_count;i++)if(start>=space->regions[i].start&&end<=space->regions[i].end){ix=i;old=space->regions[i];break;}
    if(ix==DNL_VM_MAX_REGIONS || (start>old.start&&end<old.end&&space->region_count>=DNL_VM_MAX_REGIONS)){
        dnl_spin_unlock_irqrestore(&vmm_lock,lf);return -1;
    }
    dnl_spin_unlock_irqrestore(&vmm_lock,lf);
    for(uint64_t p=start;p<end;p+=DNL_PAGE_SIZE)
        if(vmm_address_space_translate(space,p)&&vmm_address_space_unmap_page(space,p)!=0)return -1;
    lf=dnl_spin_lock_irqsave(&vmm_lock);
    if(ix>=space->region_count||space->regions[ix].start!=old.start||space->regions[ix].end!=old.end){dnl_spin_unlock_irqrestore(&vmm_lock,lf);return -1;}
    if(start==old.start&&end==old.end){for(uint32_t i=ix+1;i<space->region_count;i++)space->regions[i-1]=space->regions[i];--space->region_count;}
    else if(start==old.start)space->regions[ix].start=end;
    else if(end==old.end)space->regions[ix].end=start;
    else{for(uint32_t i=space->region_count;i>ix+1;i--)space->regions[i]=space->regions[i-1];space->regions[ix].end=start;space->regions[ix+1]=(dnl_vm_region_t){end,old.end,old.flags};++space->region_count;}
    dnl_spin_unlock_irqrestore(&vmm_lock,lf);return 0;
}

int vmm_address_space_resize_region(dnl_address_space_t *space,uint64_t start,uint64_t oldlen,uint64_t newlen,uint64_t flags){
    if(!space||(start&0xfffu)||(oldlen&0xfffu)||(newlen&0xfffu)||start<DNL_USER_VIRTUAL_BASE||
       newlen>DNL_USER_VIRTUAL_LIMIT-start||(flags&~(DNL_VM_USER|DNL_VM_WRITABLE|DNL_VM_EXECUTABLE|DNL_VM_NOCACHE|DNL_VM_DEMAND_ZERO))||
       !(flags&DNL_VM_USER)||!(flags&DNL_VM_DEMAND_ZERO))return -1;
    if(!oldlen)return newlen?vmm_address_space_add_region(space,start,newlen,flags):0;
    if(!newlen)return vmm_address_space_remove_region(space,start,oldlen);
    uint64_t oldend=start+oldlen,newend=start+newlen;
    if(newlen<oldlen)return vmm_address_space_remove_region(space,newend,oldend-newend);
    uint64_t lf=dnl_spin_lock_irqsave(&vmm_lock);int found=-1;
    for(uint32_t i=0;i<space->region_count;i++){
        if(space->regions[i].start==start&&space->regions[i].end==oldend){found=(int)i;continue;}
        if(start<space->regions[i].end&&newend>space->regions[i].start){dnl_spin_unlock_irqrestore(&vmm_lock,lf);return -1;}
    }
    if(found<0){dnl_spin_unlock_irqrestore(&vmm_lock,lf);return -1;}
    space->regions[found].end=newend;space->regions[found].flags=flags;
    dnl_spin_unlock_irqrestore(&vmm_lock,lf);return 0;
}

int vmm_address_space_protect_region(dnl_address_space_t *space,uint64_t start,uint64_t length,uint64_t flags){
    if(!space||!length||(start&0xfffu)||(length&0xfffu)||start<DNL_USER_VIRTUAL_BASE||
       length>DNL_USER_VIRTUAL_LIMIT-start||(flags&~(DNL_VM_WRITABLE|DNL_VM_EXECUTABLE|DNL_VM_NOCACHE))||
       ((flags&(DNL_VM_WRITABLE|DNL_VM_EXECUTABLE))==(DNL_VM_WRITABLE|DNL_VM_EXECUTABLE)))return -1;
    uint64_t end=start+length;dnl_vm_region_t old={0};uint32_t ix=DNL_VM_MAX_REGIONS;
    uint64_t lf=dnl_spin_lock_irqsave(&vmm_lock);
    for(uint32_t i=0;i<space->region_count;i++)if(start>=space->regions[i].start&&end<=space->regions[i].end){ix=i;old=space->regions[i];break;}
    if(ix==DNL_VM_MAX_REGIONS){dnl_spin_unlock_irqrestore(&vmm_lock,lf);return -1;}
    uint32_t extra=(start>old.start)+(end<old.end);
    if(space->region_count+extra>DNL_VM_MAX_REGIONS){dnl_spin_unlock_irqrestore(&vmm_lock,lf);return -1;}
    dnl_spin_unlock_irqrestore(&vmm_lock,lf);
    for(uint64_t p=start;p<end;p+=DNL_PAGE_SIZE)if(vmm_address_space_translate(space,p)){
        if(vmm_address_space_protect_page(space,p,DNL_VM_PRESENT|DNL_VM_USER|flags)!=0)return -1;
    }
    lf=dnl_spin_lock_irqsave(&vmm_lock);
    if(ix>=space->region_count||space->regions[ix].start!=old.start||space->regions[ix].end!=old.end){dnl_spin_unlock_irqrestore(&vmm_lock,lf);return -1;}
    uint64_t nf=(old.flags&(DNL_VM_USER|DNL_VM_DEMAND_ZERO))|flags;
    if(!extra)space->regions[ix].flags=nf;
    else if(start==old.start){
        for(uint32_t i=space->region_count;i>ix+1;i--)space->regions[i]=space->regions[i-1];
        space->regions[ix]=(dnl_vm_region_t){start,end,nf};
        space->regions[ix+1]=(dnl_vm_region_t){end,old.end,old.flags};++space->region_count;
    }else if(end==old.end){
        for(uint32_t i=space->region_count;i>ix+1;i--)space->regions[i]=space->regions[i-1];
        space->regions[ix]=(dnl_vm_region_t){old.start,start,old.flags};
        space->regions[ix+1]=(dnl_vm_region_t){start,end,nf};++space->region_count;
    }else{
        for(uint32_t i=space->region_count;i>ix+2;i--)space->regions[i]=space->regions[i-1];
        space->regions[ix]=(dnl_vm_region_t){old.start,start,old.flags};
        space->regions[ix+1]=(dnl_vm_region_t){start,end,nf};
        space->regions[ix+2]=(dnl_vm_region_t){end,old.end,old.flags};
        space->region_count+=2;
    }
    dnl_spin_unlock_irqrestore(&vmm_lock,lf);return 0;
}

void vmm_address_space_destroy(dnl_address_space_t *space) {
    if (!space)
        return;

    uint64_t flags = dnl_spin_lock_irqsave(&vmm_lock);
    const uint64_t root_physical = __atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE);
    if (!root_physical) {
        dnl_spin_unlock_irqrestore(&vmm_lock, flags);
        return;
    }
    /* Prevent any new CPU from activating this address space while it drains. */
    __atomic_fetch_or(&space->reserved, DNL_VM_SPACE_DESTROYING, __ATOMIC_ACQ_REL);
    const uint32_t self = cpu_local_current_id();
    if (read_cr3() == root_physical ||
        (self < DNL_MAX_CPUS &&
         __atomic_load_n(&active_spaces[self], __ATOMIC_ACQUIRE) == space))
        activate_kernel_locked(self);
    dnl_spin_unlock_irqrestore(&vmm_lock, flags);

    /*
     * A CPU may have acquired its activation reference just before the
     * destroying bit was set, then publish active_spaces after this point.
     * Keep nudging any CPU that publishes this space until every ref drains.
     */
    while ((__atomic_load_n(&space->reserved, __ATOMIC_ACQUIRE) &
            DNL_VM_SPACE_REF_MASK) != 0) {
        for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu) {
            if (cpu == self ||
                __atomic_load_n(&active_spaces[cpu], __ATOMIC_ACQUIRE) != space)
                continue;
            dnl_cpu_local_t *local = cpu_local_get(cpu);
            if (local && __atomic_load_n(&local->online, __ATOMIC_ACQUIRE))
                (void)lapic_send_ipi(local->apic_id, 0xf1u);
        }
        __asm__ volatile("pause");
    }

    flags = dnl_spin_lock_irqsave(&vmm_lock);
    /* Activation is blocked by the destroy bit; all references have drained. */
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu) {
        if (__atomic_load_n(&active_spaces[cpu], __ATOMIC_ACQUIRE) == space) {
            dnl_spin_unlock_irqrestore(&vmm_lock, flags);
            return;
        }
    }
    if (tlb_shootdown(root_physical, 0, 1) != 0) {
        dnl_spin_unlock_irqrestore(&vmm_lock, flags);
        return;
    }

    uint64_t *root = (uint64_t *)(uintptr_t)root_physical;
    if (root[0] & PAGE_PRESENT) {
        const uint64_t pdpt_physical = root[0] & PAGE_MASK;
        uint64_t *pdpt = (uint64_t *)(uintptr_t)pdpt_physical;
        for (unsigned i = USER_SHARED_PDPT_ENTRIES; i < 512; ++i) {
            if (!(pdpt[i] & PAGE_PRESENT) || (pdpt[i] & PAGE_LARGE))
                continue;
            uint64_t *pd = (uint64_t *)(uintptr_t)(pdpt[i] & PAGE_MASK);
            for (unsigned j = 0; j < 512; ++j) {
                if (!(pd[j] & PAGE_PRESENT) || (pd[j] & PAGE_LARGE))
                    continue;
                const uint64_t pt_physical = pd[j] & PAGE_MASK;
                uint64_t *pt = (uint64_t *)(uintptr_t)pt_physical;
                for (unsigned k = 0; k < 512; ++k)
                    if ((pt[k] & (PAGE_PRESENT | PAGE_OWNED)) ==
                        (PAGE_PRESENT | PAGE_OWNED))
                        (void)pmm_free_page(pt[k] & PAGE_MASK);
                (void)pmm_free_page(pt_physical);
            }
            (void)pmm_free_page(pdpt[i] & PAGE_MASK);
        }
        (void)pmm_free_page(pdpt_physical);
    }
    for (unsigned i = 256; i < 512; ++i)
        root[i] = 0;
    (void)pmm_free_page(root_physical);
    __atomic_store_n(&space->root_physical, 0u, __ATOMIC_RELEASE);
    space->region_count = 0;
    __atomic_store_n(&space->reserved, 0u, __ATOMIC_RELEASE);
    dnl_spin_unlock_irqrestore(&vmm_lock, flags);
}
