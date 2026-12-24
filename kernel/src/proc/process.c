#include "proc/process.h"

#include "arch/x86_64/user_mode.h"
#include "arch/x86_64/syscall.h"
#include "mm/pmm.h"
#include "mm/heap.h"
#include "mm/uaccess.h"
#include "mm/vmm.h"
#include "sched/task.h"
#include "kernel/object.h"
#include "proc/thread.h"
#include "cpu/local.h"
#include "fs/vfs.h"
#include "mtd/mtd.h"

#define PROCESS_MAX 16u

typedef enum {
    PROCESS_FREE = 0,
    PROCESS_RUNNING,
    PROCESS_EXITED,
    PROCESS_REAPING
} process_state_t;

typedef struct {
    uint64_t pid;
    uint64_t parent_pid;
    uint64_t task_id;
    uint64_t entry;
    uint64_t user_stack_top;
    uint64_t heap_base;
    uint64_t brk_current;
    uint8_t resume_context;
    dnl_x86_64_syscall_frame_t fork_frame;
    int exit_status;
    uint8_t resources_pending;
    process_state_t state;
    dnl_address_space_t address_space;
    dnl_handle_table_t handles;
    uint8_t kernel_interrupt_stack[16384] __attribute__((aligned(16)));
} process_t;

extern void dnl_x86_64_enter_user_context(const dnl_x86_64_syscall_frame_t *frame);

static process_t processes[PROCESS_MAX];
static uint64_t next_pid = DNL_PROCESS_KERNEL_PID + 1u;

static volatile uint32_t process_lock_word;
static uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    for (;;) {
        while (__atomic_load_n(&process_lock_word, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&process_lock_word, &expected, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return flags;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}

static void irq_restore(uint64_t flags) {
    __atomic_store_n(&process_lock_word, 0u, __ATOMIC_RELEASE);
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}

static process_t *find_process(uint64_t pid) {
    if (!pid)
        return 0;
    for (uint32_t i = 0; i < PROCESS_MAX; ++i)
        if (processes[i].state != PROCESS_FREE && processes[i].pid == pid)
            return &processes[i];
    return 0;
}

static void clear_process(process_t *process) {
    if (!process)
        return;
    process->pid = 0;
    process->parent_pid = 0;
    process->task_id = 0;
    process->entry = 0;
    process->user_stack_top = 0;
    process->heap_base = 0;
    process->brk_current = 0;
    process->resume_context = 0;
    for (uint32_t i = 0; i < sizeof(process->fork_frame) / sizeof(uint64_t); ++i)
        ((uint64_t *)&process->fork_frame)[i] = 0;
    process->exit_status = 0;
    process->resources_pending = 0;
    process->state = PROCESS_FREE;
    __atomic_store_n(&process->address_space.root_physical, 0u, __ATOMIC_RELEASE);
    process->address_space.region_count = 0;
    __atomic_store_n(&process->address_space.reserved, 0u, __ATOMIC_RELEASE);
}

static _Noreturn void process_task_entry(void *argument) {
    process_t *process = (process_t *)argument;
    if (!process || process->state != PROCESS_RUNNING ||
        !__atomic_load_n(&process->address_space.root_physical, __ATOMIC_ACQUIRE))
        for (;;) __asm__ volatile("cli; hlt");
    if (process->resume_context)
        dnl_x86_64_enter_user_context(&process->fork_frame);
    dnl_x86_64_enter_user_mode(process->entry, process->user_stack_top);
}


uint64_t process_current_pid(void) {
    const uint64_t task_id = scheduler_current_id();
    if (!task_id)
        return DNL_PROCESS_KERNEL_PID;
    const uint64_t flags = irq_save();
    uint64_t pid = DNL_PROCESS_KERNEL_PID;
    for (uint32_t i = 1; i < PROCESS_MAX; ++i) {
        if (processes[i].state == PROCESS_RUNNING &&
            processes[i].task_id == task_id) {
            pid = processes[i].pid;
            break;
        }
    }
    irq_restore(flags);
    if (pid == DNL_PROCESS_KERNEL_PID)
        pid = dnl_thread_owner_pid(task_id);
    return pid ? pid : DNL_PROCESS_KERNEL_PID;
}

uint64_t process_current_tid(void) {
    const uint64_t task_id = scheduler_current_id();
    if (!task_id) return DNL_PROCESS_KERNEL_PID;
    const uint64_t pid = process_current_pid();
    const uint64_t flags = irq_save();
    process_t *process = find_process(pid);
    const int is_leader = process && process->task_id == task_id;
    irq_restore(flags);
    return is_leader ? pid : task_id;
}

uint64_t process_get_parent_pid(uint64_t pid) {
    const uint64_t flags = irq_save();
    process_t *process = find_process(pid);
    const uint64_t parent = process ? process->parent_pid : 0;
    irq_restore(flags);
    return parent;
}

int process_init(void) {
    if (dnl_vfs_init() != 0) return -1;
    const uint64_t flags = irq_save();
    for (uint32_t i = 0; i < PROCESS_MAX; ++i) {
        clear_process(&processes[i]);
        dnl_handle_table_init(&processes[i].handles);
    }
    processes[0].pid = DNL_PROCESS_KERNEL_PID;
    processes[0].parent_pid = 0;
    processes[0].state = PROCESS_RUNNING;
    next_pid = DNL_PROCESS_KERNEL_PID + 1u;
    irq_restore(flags);
    int vfs_result = dnl_vfs_process_init(DNL_PROCESS_KERNEL_PID);
    if (vfs_result != 0) return vfs_result;
    int nor_result=dnl_mtd_ram_test_init();
    if(nor_result!=0)return nor_result;
    return dnl_mtd_ram_nand_init();
}

int process_create_user(uint64_t parent_pid, const uint8_t *image,
                        uint64_t image_size, uint8_t priority,
                        uint64_t *pid_out) {
    if (!image || !image_size || image_size > DNL_PAGE_SIZE || !pid_out)
        return -1;

    const uint64_t flags = irq_save();
    process_t *parent = find_process(parent_pid);
    if (!parent || parent->state != PROCESS_RUNNING) {
        irq_restore(flags);
        return -1;
    }

    process_t *process = 0;
    for (uint32_t i = 1; i < PROCESS_MAX; ++i) {
        if (processes[i].state == PROCESS_FREE) {
            process = &processes[i];
            break;
        }
    }
    if (!process) {
        irq_restore(flags);
        return -1;
    }
    clear_process(process);
    dnl_handle_table_init(&process->handles);
    process->pid = next_pid++;
    process->parent_pid = parent_pid;
    process->state = PROCESS_RUNNING;
    process->entry = DNL_USER_VIRTUAL_BASE;
    process->user_stack_top = DNL_USER_VIRTUAL_BASE + 3u * DNL_PAGE_SIZE;
    process->heap_base = DNL_USER_VIRTUAL_BASE + 3u * DNL_PAGE_SIZE;
    process->brk_current = process->heap_base;

    const uint64_t code_page = pmm_alloc_page();
    if (!code_page) {
        clear_process(process);
        irq_restore(flags);
        return -1;
    }

    volatile uint64_t *zero = (volatile uint64_t *)(uintptr_t)code_page;
    for (uint32_t i = 0; i < 512u; ++i)
        zero[i] = 0;
    uint8_t *destination = (uint8_t *)(uintptr_t)code_page;
    for (uint64_t i = 0; i < image_size; ++i)
        destination[i] = image[i];

    if (vmm_address_space_create(&process->address_space) != 0) {
        (void)pmm_free_page(code_page);
        clear_process(process);
        irq_restore(flags);
        return -1;
    }
    if (vmm_address_space_map_page(&process->address_space,
            DNL_USER_VIRTUAL_BASE, code_page,
            DNL_VM_PRESENT | DNL_VM_USER | DNL_VM_EXECUTABLE | DNL_VM_OWNED) != 0) {
        vmm_address_space_destroy(&process->address_space);
        (void)pmm_free_page(code_page);
        clear_process(process);
        irq_restore(flags);
        return -1;
    }
    if (vmm_address_space_add_region(&process->address_space,
            DNL_USER_VIRTUAL_BASE + DNL_PAGE_SIZE, DNL_PAGE_SIZE,
            DNL_VM_USER | DNL_VM_WRITABLE | DNL_VM_DEMAND_ZERO) != 0 ||
        vmm_address_space_add_region(&process->address_space,
            DNL_USER_VIRTUAL_BASE + 2u * DNL_PAGE_SIZE, DNL_PAGE_SIZE,
            DNL_VM_USER | DNL_VM_WRITABLE | DNL_VM_DEMAND_ZERO) != 0) {
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(flags);
        return -1;
    }

    /*
     * Keep the task on the creator CPU until its address space, process
     * identity and VFS state are fully published. A remote CPU must not run
     * it between scheduler_create_task() and scheduler_configure_task().
     */
    const uint64_t creator_affinity = 1ull << scheduler_current_cpu_id();
    const int task_id = scheduler_create_task(process_task_entry, process,
                                               priority, creator_affinity);
    if (task_id < 0 ||
        scheduler_configure_task((uint64_t)task_id, &process->address_space,
            (uint64_t)(uintptr_t)(process->kernel_interrupt_stack +
                                  sizeof(process->kernel_interrupt_stack))) != 0) {
        if (task_id > 0)
            (void)scheduler_terminate_task((uint64_t)task_id);
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(flags);
        return -1;
    }

    process->task_id = (uint64_t)task_id;
    if (dnl_vfs_process_init(process->pid) != 0) {
        (void)scheduler_terminate_task((uint64_t)task_id);
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(flags);
        return -1;
    }
    *pid_out = process->pid;
    if (scheduler_set_affinity((uint64_t)task_id,
                               cpu_local_online_mask()) != 0) {
        *pid_out = 0;
        (void)scheduler_terminate_task((uint64_t)task_id);
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(flags);
        return -1;
    }
    irq_restore(flags);
    return 0;
}



static void elf64_compute_auxv_phdr(const uint8_t *image, uint64_t image_size,
                                    const dnl_elf64_load_segment_t *segments,
                                    uint32_t segment_count,
                                    uint64_t *phdr_out, uint64_t *phent_out,
                                    uint64_t *phnum_out) {
    *phdr_out = 0;
    *phent_out = 0;
    *phnum_out = 0;
    if (!image || image_size < 64u) return;
    uint64_t phoff = 0;
    uint16_t phent = 0, phnum = 0;
    for (int i = 0; i < 8; ++i)
        phoff |= (uint64_t)image[32 + i] << (i * 8);
    phent = (uint16_t)image[54] | ((uint16_t)image[55] << 8);
    phnum = (uint16_t)image[56] | ((uint16_t)image[57] << 8);
    *phent_out = phent;
    *phnum_out = phnum;
    for (uint32_t i = 0; i < segment_count; ++i) {
        const dnl_elf64_load_segment_t *seg = &segments[i];
        if (phoff >= seg->file_offset &&
            phoff - seg->file_offset < seg->file_size) {
            *phdr_out = seg->virtual_address + (phoff - seg->file_offset);
            break;
        }
    }
}

int process_create_user_elf(uint64_t parent_pid, const uint8_t *image,
                            uint64_t image_size,
                            const dnl_elf64_load_segment_t *segments,
                            uint32_t segment_count, uint64_t entry,
                            uint8_t priority, uint64_t *pid_out) {
    if (!image || !image_size || !segments || !segment_count ||
        segment_count > DNL_ELF64_MAX_LOAD_SEGMENTS || !pid_out ||
        entry < DNL_USER_VIRTUAL_BASE || entry >= DNL_USER_VIRTUAL_LIMIT)
        return -1;

    uint64_t total_pages = 0;
    for (uint32_t i = 0; i < segment_count; ++i) {
        const dnl_elf64_load_segment_t *segment = &segments[i];
        if (!segment->memory_size || segment->file_size > segment->memory_size ||
            segment->file_offset > image_size ||
            segment->file_size > image_size - segment->file_offset ||
            segment->virtual_address < DNL_USER_VIRTUAL_BASE ||
            segment->virtual_address >= DNL_USER_VIRTUAL_LIMIT ||
            segment->memory_size > DNL_USER_VIRTUAL_LIMIT - segment->virtual_address ||
            ((segment->flags & (DNL_ELF64_PF_W | DNL_ELF64_PF_X)) ==
             (DNL_ELF64_PF_W | DNL_ELF64_PF_X)))
            return -1;
        const uint64_t first = segment->virtual_address & ~(DNL_PAGE_SIZE - 1u);
        const uint64_t end = segment->virtual_address + segment->memory_size;
        const uint64_t last = (end + DNL_PAGE_SIZE - 1u) & ~(DNL_PAGE_SIZE - 1u);
        const uint64_t pages = (last - first) / DNL_PAGE_SIZE;
        if (pages > 4096u - total_pages)
            return -1;
        total_pages += pages;
    }

    const uint64_t irq_flags = irq_save();
    process_t *parent = find_process(parent_pid);
    if (!parent || parent->state != PROCESS_RUNNING) {
        irq_restore(irq_flags);
        return -1;
    }

    process_t *process = 0;
    for (uint32_t i = 1; i < PROCESS_MAX; ++i) {
        if (processes[i].state == PROCESS_FREE) {
            process = &processes[i];
            break;
        }
    }
    if (!process) {
        irq_restore(irq_flags);
        return -1;
    }

    clear_process(process);
    process->pid = next_pid++;
    process->parent_pid = parent_pid;
    process->state = PROCESS_RUNNING;
    process->entry = entry;

    if (vmm_address_space_create(&process->address_space) != 0) {
        clear_process(process);
        irq_restore(irq_flags);
        return -1;
    }

    for (uint32_t i = 0; i < segment_count; ++i) {
        const dnl_elf64_load_segment_t *segment = &segments[i];
        const uint64_t segment_end = segment->virtual_address + segment->memory_size;
        const uint64_t file_end = segment->virtual_address + segment->file_size;
        const uint64_t first_page =
            segment->virtual_address & ~(DNL_PAGE_SIZE - 1u);
        const uint64_t end_page =
            (segment_end + DNL_PAGE_SIZE - 1u) & ~(DNL_PAGE_SIZE - 1u);
        uint64_t file_page_end =
            (file_end + DNL_PAGE_SIZE - 1u) & ~(DNL_PAGE_SIZE - 1u);
        if (file_page_end > end_page)
            file_page_end = end_page;

        /* Materialize file-backed pages; leave whole BSS pages demand-zero. */
        for (uint64_t page = first_page; page < file_page_end;
             page += DNL_PAGE_SIZE) {
            const uint64_t physical = pmm_alloc_page();
            if (!physical) {
                vmm_address_space_destroy(&process->address_space);
                clear_process(process);
                irq_restore(irq_flags);
                return -1;
            }
            volatile uint64_t *words = (volatile uint64_t *)(uintptr_t)physical;
            for (uint32_t word = 0; word < 512u; ++word)
                words[word] = 0;

            const uint64_t copy_start =
                page > segment->virtual_address ? page : segment->virtual_address;
            const uint64_t page_end = page + DNL_PAGE_SIZE;
            const uint64_t copy_end = page_end < file_end ? page_end : file_end;
            if (copy_start < copy_end) {
                const uint64_t source_offset =
                    segment->file_offset + (copy_start - segment->virtual_address);
                uint8_t *destination =
                    (uint8_t *)(uintptr_t)physical + (copy_start - page);
                for (uint64_t byte = 0; byte < copy_end - copy_start; ++byte)
                    destination[byte] = image[source_offset + byte];
            }

            uint64_t map_flags = DNL_VM_PRESENT | DNL_VM_USER | DNL_VM_OWNED;
            if (segment->flags & DNL_ELF64_PF_W)
                map_flags |= DNL_VM_WRITABLE;
            if (segment->flags & DNL_ELF64_PF_X)
                map_flags |= DNL_VM_EXECUTABLE;
            if (vmm_address_space_map_page(&process->address_space, page,
                                           physical, map_flags) != 0) {
                (void)pmm_free_page(physical);
                vmm_address_space_destroy(&process->address_space);
                clear_process(process);
                irq_restore(irq_flags);
                return -1;
            }
        }

        if (file_page_end < end_page) {
            uint64_t region_flags = DNL_VM_USER | DNL_VM_DEMAND_ZERO;
            if (segment->flags & DNL_ELF64_PF_W)
                region_flags |= DNL_VM_WRITABLE;
            if (segment->flags & DNL_ELF64_PF_X)
                region_flags |= DNL_VM_EXECUTABLE;
            if (vmm_address_space_add_region(&process->address_space,
                    file_page_end, end_page - file_page_end,
                    region_flags) != 0) {
                vmm_address_space_destroy(&process->address_space);
                clear_process(process);
                irq_restore(irq_flags);
                return -1;
            }
        }
    }

    uint64_t image_end = DNL_USER_VIRTUAL_BASE;
    for (uint32_t i = 0; i < segment_count; ++i) {
        const uint64_t end = segments[i].virtual_address + segments[i].memory_size;
        if (end > image_end) image_end = end;
    }
    if (image_end > UINT64_MAX - (DNL_PAGE_SIZE - 1u)) {
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(irq_flags);
        return -1;
    }
    process->heap_base = (image_end + DNL_PAGE_SIZE - 1u) & ~(DNL_PAGE_SIZE - 1u);
    process->brk_current = process->heap_base;
    if (process->heap_base >= DNL_USER_VIRTUAL_LIMIT - 0x10000ull - 4u * DNL_PAGE_SIZE) {
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(irq_flags);
        return -1;
    }

    /* Four writable, non-executable stack pages with a 64 KiB unmapped gap. */
    const uint64_t stack_top = DNL_USER_VIRTUAL_LIMIT - 0x10000ull;
    const uint64_t stack_bottom = stack_top - 4u * DNL_PAGE_SIZE;
    for (uint64_t page = stack_bottom; page < stack_top; page += DNL_PAGE_SIZE) {
        const uint64_t physical = pmm_alloc_page();
        if (!physical) {
            vmm_address_space_destroy(&process->address_space);
            clear_process(process);
            irq_restore(irq_flags);
            return -1;
        }
        volatile uint64_t *words = (volatile uint64_t *)(uintptr_t)physical;
        for (uint32_t word = 0; word < 512u; ++word)
            words[word] = 0;
        if (vmm_address_space_map_page(&process->address_space, page, physical,
                DNL_VM_PRESENT | DNL_VM_USER | DNL_VM_WRITABLE |
                DNL_VM_OWNED) != 0) {
            (void)pmm_free_page(physical);
            vmm_address_space_destroy(&process->address_space);
            clear_process(process);
            irq_restore(irq_flags);
            return -1;
        }
    }

    /* Musl-compatible SysV AMD64 initial stack with argv[0], 16-byte AT_RANDOM, and auxv. */
    uint64_t aux_phdr = 0, aux_phent = 0, aux_phnum = 0;
    elf64_compute_auxv_phdr(image, image_size, segments, segment_count,
                            &aux_phdr, &aux_phent, &aux_phnum);
    const uint64_t random_va = stack_top - 16u;
    const uint64_t argv0_va = stack_top - 32u;
    /* 16-byte aligned top for 1 (argc) + 2 (argv+NULL) + 1 (envp NULL) + 24 (12 auxv pairs) = 28 qwords. */
    const uint64_t initial_stack = stack_top - 32u - 28u * sizeof(uint64_t);
    const uint64_t top_page_phys =
        vmm_address_space_translate(&process->address_space, stack_top - DNL_PAGE_SIZE);
    if (!top_page_phys) {
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(irq_flags);
        return -1;
    }
    volatile uint8_t *top_page = (volatile uint8_t *)(uintptr_t)top_page_phys;
    const uint64_t ticks_seed = scheduler_ticks() ^ (process->pid * 0x9e3779b97f4a7c15ull);
    for (uint32_t i = 0; i < 8u; ++i) {
        top_page[DNL_PAGE_SIZE - 16u + i] = (uint8_t)(ticks_seed >> (i * 8u));
        top_page[DNL_PAGE_SIZE - 8u + i] = (uint8_t)((ticks_seed ^ 0xa5a55a5a55aa1234ull) >> (i * 8u));
    }
    static const char default_argv0[] = "hush";
    for (uint32_t i = 0; i < sizeof(default_argv0); ++i)
        top_page[DNL_PAGE_SIZE - 32u + i] = (uint8_t)default_argv0[i];
    volatile uint64_t *sw = (volatile uint64_t *)(uintptr_t)(top_page_phys + DNL_PAGE_SIZE - 32u - 28u * sizeof(uint64_t));
    uint32_t idx = 0;
    sw[idx++] = 1u;                 /* argc */
    sw[idx++] = argv0_va;           /* argv[0] */
    sw[idx++] = 0u;                 /* argv[1] = NULL */
    sw[idx++] = 0u;                 /* envp[0] = NULL */
    sw[idx++] = 3u;  sw[idx++] = aux_phdr;       /* AT_PHDR */
    sw[idx++] = 4u;  sw[idx++] = aux_phent;      /* AT_PHENT */
    sw[idx++] = 5u;  sw[idx++] = aux_phnum;      /* AT_PHNUM */
    sw[idx++] = 6u;  sw[idx++] = DNL_PAGE_SIZE;  /* AT_PAGESZ */
    sw[idx++] = 9u;  sw[idx++] = entry;          /* AT_ENTRY */
    sw[idx++] = 11u; sw[idx++] = 0u;             /* AT_UID */
    sw[idx++] = 12u; sw[idx++] = 0u;             /* AT_EUID */
    sw[idx++] = 13u; sw[idx++] = 0u;             /* AT_GID */
    sw[idx++] = 14u; sw[idx++] = 0u;             /* AT_EGID */
    sw[idx++] = 23u; sw[idx++] = 0u;             /* AT_SECURE */
    sw[idx++] = 25u; sw[idx++] = random_va;      /* AT_RANDOM */
    sw[idx++] = 0u;  sw[idx++] = 0u;             /* AT_NULL */
    process->user_stack_top = initial_stack;

    /*
     * Keep the task on the creator CPU until its address space, process
     * identity and VFS state are fully published. A remote CPU must not run
     * it between scheduler_create_task() and scheduler_configure_task().
     */
    const uint64_t creator_affinity = 1ull << scheduler_current_cpu_id();
    const int task_id = scheduler_create_task(process_task_entry, process,
                                               priority, creator_affinity);
    if (task_id < 0 ||
        scheduler_configure_task((uint64_t)task_id, &process->address_space,
            (uint64_t)(uintptr_t)(process->kernel_interrupt_stack +
                                  sizeof(process->kernel_interrupt_stack))) != 0) {
        if (task_id > 0)
            (void)scheduler_terminate_task((uint64_t)task_id);
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(irq_flags);
        return -1;
    }

    process->task_id = (uint64_t)task_id;
    if (dnl_vfs_process_init(process->pid) != 0) {
        (void)scheduler_terminate_task((uint64_t)task_id);
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(irq_flags);
        return -1;
    }
    *pid_out = process->pid;
    if (scheduler_set_affinity((uint64_t)task_id,
                               cpu_local_online_mask()) != 0) {
        *pid_out = 0;
        (void)scheduler_terminate_task((uint64_t)task_id);
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(irq_flags);
        return -1;
    }
    irq_restore(irq_flags);
    return 0;
}


_Noreturn void process_exit_current(int status) {
    const uint64_t pid = process_current_pid();
    if (!pid || pid == DNL_PROCESS_KERNEL_PID)
        for (;;) __asm__ volatile("cli; hlt");

    /* Linux exit_group semantics: stop sibling tasks before publishing exit. */
    dnl_thread_terminate_process(pid);

    uint64_t flags = irq_save();
    process_t *process = find_process(pid);
    if (!process || process->state != PROCESS_RUNNING) {
        irq_restore(flags);
        for (;;) __asm__ volatile("cli; hlt");
    }
    const uint64_t current_task = scheduler_current_id();
    const uint64_t leader_task = process->task_id;
    irq_restore(flags);

    /* exit_group from a non-leader thread must also stop the leader task. */
    if (leader_task && leader_task != current_task) {
        (void)scheduler_terminate_task(leader_task);
        while (!scheduler_task_stopped(leader_task))
            __asm__ volatile("pause");
    }

    flags = irq_save();
    process = find_process(pid);
    if (!process || process->state != PROCESS_RUNNING) {
        irq_restore(flags);
        for (;;) __asm__ volatile("cli; hlt");
    }
    process->exit_status = status & 0xff;
    process->resources_pending = 1;
    process->task_id = 0;
    process->state = PROCESS_EXITED;

    for (uint32_t i = 1; i < PROCESS_MAX; ++i) {
        if (processes[i].state != PROCESS_FREE &&
            processes[i].parent_pid == pid)
            processes[i].parent_pid = DNL_PROCESS_KERNEL_PID;
    }
    process_t *parent = find_process(process->parent_pid);
    if (!parent || parent->state != PROCESS_RUNNING)
        process->parent_pid = DNL_PROCESS_KERNEL_PID;
    irq_restore(flags);

    scheduler_exit_current();
    __builtin_unreachable();
}

int process_terminate(uint64_t pid, int exit_status) {
    if (!pid || pid == DNL_PROCESS_KERNEL_PID)
        return -1;
    const uint64_t flags = irq_save();
    process_t *process = find_process(pid);
    if (!process || process->state != PROCESS_RUNNING ||
        scheduler_terminate_task(process->task_id) != 0) {
        irq_restore(flags);
        return -1;
    }

    dnl_thread_terminate_process(pid);
    dnl_handle_table_close_all(&process->handles);
    dnl_vfs_process_close_all(pid);
    vmm_address_space_destroy(&process->address_space);
    process->task_id = 0;
    process->state = PROCESS_EXITED;
    process->exit_status = exit_status;

    /* Reparent live children to the kernel reaper before the parent disappears. */
    for (uint32_t i = 1; i < PROCESS_MAX; ++i) {
        if (processes[i].state != PROCESS_FREE &&
            processes[i].parent_pid == pid)
            processes[i].parent_pid = DNL_PROCESS_KERNEL_PID;
    }

    process_t *parent = find_process(process->parent_pid);
    if (!parent || parent->state != PROCESS_RUNNING)
        clear_process(process);

    irq_restore(flags);
    return 0;
}

int process_wait(uint64_t parent_pid, uint64_t child_pid, int *exit_status) {
    if (!parent_pid || !child_pid || !exit_status)
        return -1;
    const uint64_t flags = irq_save();
    process_t *parent = find_process(parent_pid);
    process_t *child = find_process(child_pid);
    if (!parent || parent->state != PROCESS_RUNNING || !child ||
        child->parent_pid != parent_pid) {
        irq_restore(flags);
        return -1;
    }
    if (child->state == PROCESS_RUNNING ||
        child->state == PROCESS_REAPING) {
        irq_restore(flags);
        return DNL_PROCESS_WAIT_RUNNING;
    }
    const int result_status = child->exit_status;
    const int release_resources = child->resources_pending != 0;
    if (release_resources) {
        child->resources_pending = 0;
        child->state = PROCESS_REAPING;
        irq_restore(flags);

        /* The exiting task has switched away before its parent can reap it. */
        dnl_handle_table_close_all(&child->handles);
        dnl_vfs_process_close_all(child_pid);
        vmm_address_space_destroy(&child->address_space);

        const uint64_t reap_flags = irq_save();
        if (child->state == PROCESS_REAPING && child->pid == child_pid)
            clear_process(child);
        irq_restore(reap_flags);
    } else {
        clear_process(child);
        irq_restore(flags);
    }
    *exit_status = result_status;
    return 0;
}



int64_t process_fork(const dnl_x86_64_syscall_frame_t *frame) {
    if (!frame) return -22;
    const uint64_t parent_pid = process_current_pid();
    if (!parent_pid || parent_pid == DNL_PROCESS_KERNEL_PID ||
        dnl_thread_count(parent_pid) != 0)
        return -11;
    const uint64_t flags = irq_save();
    process_t *parent = find_process(parent_pid);
    if (!parent || parent->state != PROCESS_RUNNING) {
        irq_restore(flags);
        return -3;
    }
    process_t *child = 0;
    for (uint32_t i = 1; i < PROCESS_MAX; ++i)
        if (processes[i].state == PROCESS_FREE) { child = &processes[i]; break; }
    if (!child) { irq_restore(flags); return -11; }
    clear_process(child);
    dnl_handle_table_init(&child->handles);
    child->pid = next_pid++;
    child->parent_pid = parent_pid;
    child->state = PROCESS_RUNNING;
    child->entry = frame->rcx;
    child->user_stack_top = frame->user_rsp;
    child->heap_base = parent->heap_base;
    child->brk_current = parent->brk_current;
    child->resume_context = 1;
    child->fork_frame = *frame;
    child->fork_frame.rax = 0;
    if (vmm_address_space_clone(&parent->address_space,
                                &child->address_space) != 0) {
        clear_process(child);
        irq_restore(flags);
        return -12;
    }
    if (dnl_vfs_process_clone(parent_pid, child->pid) != 0) {
        vmm_address_space_destroy(&child->address_space);
        clear_process(child);
        irq_restore(flags);
        return -12;
    }
    const uint64_t creator_affinity = 1ull << scheduler_current_cpu_id();
    const int task_id = scheduler_create_task(process_task_entry, child,
                                               DNL_TASK_PRIORITY_NORMAL,
                                               creator_affinity);
    if (task_id < 0 ||
        scheduler_configure_task((uint64_t)task_id, &child->address_space,
            (uint64_t)(uintptr_t)(child->kernel_interrupt_stack +
                                  sizeof(child->kernel_interrupt_stack))) != 0) {
        if (task_id > 0) (void)scheduler_terminate_task((uint64_t)task_id);
        dnl_vfs_process_close_all(child->pid);
        vmm_address_space_destroy(&child->address_space);
        clear_process(child);
        irq_restore(flags);
        return -11;
    }
    child->task_id = (uint64_t)task_id;
    if (scheduler_set_affinity((uint64_t)task_id,
                               cpu_local_online_mask()) != 0) {
        (void)scheduler_terminate_task((uint64_t)task_id);
        dnl_vfs_process_close_all(child->pid);
        vmm_address_space_destroy(&child->address_space);
        clear_process(child);
        irq_restore(flags);
        return -11;
    }
    const uint64_t result_pid = child->pid;
    irq_restore(flags);
    return (int64_t)result_pid;
}

int64_t process_wait4(uint64_t parent_pid, int64_t selector, int *status) {
    if (!parent_pid || !status || (selector != -1 && selector <= 0))
        return -22;
    const uint64_t flags = irq_save();
    process_t *parent = find_process(parent_pid);
    if (!parent || parent->state != PROCESS_RUNNING) {
        irq_restore(flags);
        return -3;
    }
    process_t *child = 0;
    process_t *running_child = 0;
    for (uint32_t i = 1; i < PROCESS_MAX; ++i) {
        if (processes[i].state == PROCESS_FREE ||
            processes[i].parent_pid != parent_pid)
            continue;
        if (selector != -1 && processes[i].pid != (uint64_t)selector)
            continue;
        if (processes[i].state == PROCESS_EXITED) { child = &processes[i]; break; }
        if (!running_child) running_child = &processes[i];
    }
    if (!child) child = running_child;
    if (!child) { irq_restore(flags); return -10; }
    if (child->state == PROCESS_RUNNING || child->state == PROCESS_REAPING) {
        irq_restore(flags);
        return DNL_PROCESS_WAIT_RUNNING;
    }
    const uint64_t child_pid = child->pid;
    *status = (child->exit_status & 0xff) << 8;
    const int cleanup = child->resources_pending != 0;
    if (cleanup) {
        child->resources_pending = 0;
        child->state = PROCESS_REAPING;
        irq_restore(flags);
        dnl_handle_table_close_all(&child->handles);
        dnl_vfs_process_close_all(child_pid);
        vmm_address_space_destroy(&child->address_space);
        const uint64_t finish = irq_save();
        if (child->state == PROCESS_REAPING && child->pid == child_pid)
            clear_process(child);
        irq_restore(finish);
    } else {
        clear_process(child);
        irq_restore(flags);
    }
    return (int64_t)child_pid;
}


#define DNL_EXEC_VECTOR_MAX 16u
#define DNL_EXEC_STRING_MAX 256u
#define DNL_EXEC_STACK_SIZE (4u * DNL_PAGE_SIZE)
typedef struct {
    uint32_t count, used;
    uint16_t offsets[DNL_EXEC_VECTOR_MAX];
    uint16_t lengths[DNL_EXEC_VECTOR_MAX];
    char data[4096];
} exec_vector_t;

static int process_copy_exec_vector(dnl_address_space_t *space,
                                    uint64_t user_vector,
                                    exec_vector_t *vector) {
    vector->count=0;vector->used=0;
    if(!user_vector)return 0;
    for(uint32_t i=0;i<DNL_EXEC_VECTOR_MAX;i++){
        if(user_vector>UINT64_MAX-(uint64_t)i*sizeof(uint64_t))return -14;
        uint64_t user_string=0;
        if(copy_from_user(space,&user_string,
                user_vector+(uint64_t)i*sizeof(uint64_t),sizeof(user_string))!=0)return -14;
        if(!user_string)return 0;
        if(vector->used>=sizeof(vector->data))return -7;
        vector->offsets[i]=(uint16_t)vector->used;
        uint32_t copied=0;
        for(;copied<DNL_EXEC_STRING_MAX;copied++){
            char ch;
            if(user_string>UINT64_MAX-copied ||
               copy_from_user(space,&ch,user_string+copied,1)!=0)return -14;
            if(vector->used>=sizeof(vector->data))return -7;
            vector->data[vector->used++]=ch;
            if(!ch)break;
        }
        if(copied==DNL_EXEC_STRING_MAX)return -7;
        vector->lengths[i]=(uint16_t)(copied+1u);
        vector->count++;
    }
    return -7;
}

static void exec_stack_push(uint8_t *stack,uint64_t *cursor,uint64_t value){
    *cursor-=sizeof(uint64_t);
    for(uint32_t i=0;i<8;i++)stack[*cursor+i]=(uint8_t)(value>>(i*8u));
}

static int process_build_exec_space(dnl_address_space_t *space,
                                    const uint8_t *image,uint64_t image_size,
                                    const dnl_elf64_load_segment_t *segments,
                                    uint32_t segment_count,uint64_t entry,
                                    const exec_vector_t *argv,
                                    const exec_vector_t *envp,
                                    uint64_t *stack_pointer,
                                    uint64_t *heap_base_out) {
    if(vmm_address_space_create(space)!=0)return -12;
    uint64_t image_end=DNL_USER_VIRTUAL_BASE;
    for(uint32_t i=0;i<segment_count;i++){
        const dnl_elf64_load_segment_t *seg=&segments[i];
        if(!seg->memory_size||seg->file_size>seg->memory_size||
           seg->file_offset>image_size||seg->file_size>image_size-seg->file_offset||
           seg->virtual_address<DNL_USER_VIRTUAL_BASE||
           seg->virtual_address>=DNL_USER_VIRTUAL_LIMIT||
           seg->memory_size>DNL_USER_VIRTUAL_LIMIT-seg->virtual_address){
            vmm_address_space_destroy(space);return -8;
        }
        const uint64_t seg_end=seg->virtual_address+seg->memory_size;
        if(seg_end>image_end)image_end=seg_end;
        const uint64_t file_end=seg->virtual_address+seg->file_size;
        const uint64_t first=seg->virtual_address&~(DNL_PAGE_SIZE-1u);
        const uint64_t end=(seg_end+DNL_PAGE_SIZE-1u)&~(DNL_PAGE_SIZE-1u);
        uint64_t file_page_end=(file_end+DNL_PAGE_SIZE-1u)&~(DNL_PAGE_SIZE-1u);
        if(file_page_end>end)file_page_end=end;
        for(uint64_t page=first;page<file_page_end;page+=DNL_PAGE_SIZE){
            uint64_t physical=pmm_alloc_page();
            if(!physical){vmm_address_space_destroy(space);return -12;}
            volatile uint64_t *words=(volatile uint64_t *)(uintptr_t)physical;
            for(uint32_t w=0;w<512;w++)words[w]=0;
            uint64_t copy_start=page>seg->virtual_address?page:seg->virtual_address;
            uint64_t page_end=page+DNL_PAGE_SIZE;
            uint64_t copy_end=page_end<file_end?page_end:file_end;
            if(copy_start<copy_end){
                uint64_t source=seg->file_offset+(copy_start-seg->virtual_address);
                uint8_t *dest=(uint8_t *)(uintptr_t)physical+(copy_start-page);
                for(uint64_t b=0;b<copy_end-copy_start;b++)dest[b]=image[source+b];
            }
            uint64_t flags=DNL_VM_PRESENT|DNL_VM_USER|DNL_VM_OWNED;
            if(seg->flags&DNL_ELF64_PF_W)flags|=DNL_VM_WRITABLE;
            if(seg->flags&DNL_ELF64_PF_X)flags|=DNL_VM_EXECUTABLE;
            if(vmm_address_space_map_page(space,page,physical,flags)!=0){
                (void)pmm_free_page(physical);vmm_address_space_destroy(space);return -12;
            }
        }
        if(file_page_end<end){
            uint64_t flags=DNL_VM_USER|DNL_VM_DEMAND_ZERO;
            if(seg->flags&DNL_ELF64_PF_W)flags|=DNL_VM_WRITABLE;
            if(seg->flags&DNL_ELF64_PF_X)flags|=DNL_VM_EXECUTABLE;
            if(vmm_address_space_add_region(space,file_page_end,
                    end-file_page_end,flags)!=0){vmm_address_space_destroy(space);return -8;}
        }
    }
    const uint64_t stack_top=DNL_USER_VIRTUAL_LIMIT-0x10000ull;
    const uint64_t stack_bottom=stack_top-DNL_EXEC_STACK_SIZE;
    if(image_end>UINT64_MAX-(DNL_PAGE_SIZE-1u)){vmm_address_space_destroy(space);return -8;}
    const uint64_t heap_base=(image_end+DNL_PAGE_SIZE-1u)&~(DNL_PAGE_SIZE-1u);
    if(heap_base>=stack_bottom){vmm_address_space_destroy(space);return -8;}
    for(uint64_t page=stack_bottom;page<stack_top;page+=DNL_PAGE_SIZE){
        uint64_t physical=pmm_alloc_page();
        if(!physical){vmm_address_space_destroy(space);return -12;}
        volatile uint64_t *words=(volatile uint64_t *)(uintptr_t)physical;
        for(uint32_t w=0;w<512;w++)words[w]=0;
        if(vmm_address_space_map_page(space,page,physical,
            DNL_VM_PRESENT|DNL_VM_USER|DNL_VM_WRITABLE|DNL_VM_OWNED)!=0){
            (void)pmm_free_page(physical);vmm_address_space_destroy(space);return -12;
        }
    }
    uint8_t *stack=(uint8_t *)kmalloc(DNL_EXEC_STACK_SIZE);
    if(!stack){vmm_address_space_destroy(space);return -12;}
    for(uint32_t i=0;i<DNL_EXEC_STACK_SIZE;i++)stack[i]=0;
    uint64_t argv_user[DNL_EXEC_VECTOR_MAX]={0},envp_user[DNL_EXEC_VECTOR_MAX]={0};
    uint64_t cursor=DNL_EXEC_STACK_SIZE;
    for(uint32_t i=argv->count;i>0;i--){
        uint32_t n=i-1;uint32_t len=argv->lengths[n];cursor-=len;
        for(uint32_t b=0;b<len;b++)stack[cursor+b]=argv->data[argv->offsets[n]+b];
        argv_user[n]=stack_bottom+cursor;
    }
    for(uint32_t i=envp->count;i>0;i--){
        uint32_t n=i-1;uint32_t len=envp->lengths[n];cursor-=len;
        for(uint32_t b=0;b<len;b++)stack[cursor+b]=envp->data[envp->offsets[n]+b];
        envp_user[n]=stack_bottom+cursor;
    }
    cursor-=16u;
    uint64_t exec_rand_seed=scheduler_ticks()^0x5a5aa5a512345678ull;
    for(uint32_t i=0;i<8u;i++){stack[cursor+i]=(uint8_t)(exec_rand_seed>>(i*8u));stack[cursor+8u+i]=(uint8_t)((exec_rand_seed^0xdeadbeefcafebabeull)>>(i*8u));}
    const uint64_t exec_random_va=stack_bottom+cursor;
    uint64_t aux_phdr=0,aux_phent=0,aux_phnum=0;
    elf64_compute_auxv_phdr(image,image_size,segments,segment_count,&aux_phdr,&aux_phent,&aux_phnum);
    const uint64_t target_mod=(8u+8u*(argv->count+envp->count))&15u;
    uint64_t aligned=(cursor&~15ull)|target_mod;
    if(aligned>cursor)aligned-=16u;
    cursor=aligned;
    exec_stack_push(stack,&cursor,0); exec_stack_push(stack,&cursor,0);               /* AT_NULL */
    exec_stack_push(stack,&cursor,exec_random_va); exec_stack_push(stack,&cursor,25); /* AT_RANDOM */
    exec_stack_push(stack,&cursor,0); exec_stack_push(stack,&cursor,23);              /* AT_SECURE */
    exec_stack_push(stack,&cursor,0); exec_stack_push(stack,&cursor,14);              /* AT_EGID */
    exec_stack_push(stack,&cursor,0); exec_stack_push(stack,&cursor,13);              /* AT_GID */
    exec_stack_push(stack,&cursor,0); exec_stack_push(stack,&cursor,12);              /* AT_EUID */
    exec_stack_push(stack,&cursor,0); exec_stack_push(stack,&cursor,11);              /* AT_UID */
    exec_stack_push(stack,&cursor,entry); exec_stack_push(stack,&cursor,9);           /* AT_ENTRY */
    exec_stack_push(stack,&cursor,DNL_PAGE_SIZE); exec_stack_push(stack,&cursor,6);   /* AT_PAGESZ */
    exec_stack_push(stack,&cursor,aux_phnum); exec_stack_push(stack,&cursor,5);       /* AT_PHNUM */
    exec_stack_push(stack,&cursor,aux_phent); exec_stack_push(stack,&cursor,4);       /* AT_PHENT */
    exec_stack_push(stack,&cursor,aux_phdr); exec_stack_push(stack,&cursor,3);        /* AT_PHDR */
    exec_stack_push(stack,&cursor,0);
    for(uint32_t i=envp->count;i>0;i--)exec_stack_push(stack,&cursor,envp_user[i-1]);
    exec_stack_push(stack,&cursor,0);
    for(uint32_t i=argv->count;i>0;i--)exec_stack_push(stack,&cursor,argv_user[i-1]);
    exec_stack_push(stack,&cursor,argv->count);
    if(cursor>=DNL_EXEC_STACK_SIZE){(void)kfree(stack);vmm_address_space_destroy(space);return -7;}
    for(uint32_t page=0;page<4;page++){
        uint64_t physical=vmm_address_space_translate(space,stack_bottom+(uint64_t)page*DNL_PAGE_SIZE);
        if(!physical){(void)kfree(stack);vmm_address_space_destroy(space);return -12;}
        volatile uint8_t *dest=(volatile uint8_t *)(uintptr_t)physical;
        for(uint32_t b=0;b<DNL_PAGE_SIZE;b++)dest[b]=stack[(uint64_t)page*DNL_PAGE_SIZE+b];
    }
    *stack_pointer=stack_bottom+cursor;
    *heap_base_out=heap_base;
    (void)kfree(stack);
    return 0;
}

int process_exec_elf(dnl_x86_64_syscall_frame_t *frame,
                     const uint8_t *image,uint64_t image_size,
                     const dnl_elf64_load_segment_t *segments,
                     uint32_t segment_count,uint64_t entry,
                     uint64_t user_argv,uint64_t user_envp) {
    if(!frame||!image||!segments||!segment_count)return -22;
    const uint64_t pid=process_current_pid();
    if(!pid||pid==DNL_PROCESS_KERNEL_PID||process_current_tid()!=pid)return -38;
    dnl_address_space_t *old_space=process_get_address_space(pid);
    if(!old_space)return -14;
    exec_vector_t *argv=(exec_vector_t *)kmalloc(sizeof(exec_vector_t));
    exec_vector_t *envp=(exec_vector_t *)kmalloc(sizeof(exec_vector_t));
    if(!argv||!envp){if(argv)(void)kfree(argv);if(envp)(void)kfree(envp);return -12;}
    int result=process_copy_exec_vector(old_space,user_argv,argv);
    if(!result)result=process_copy_exec_vector(old_space,user_envp,envp);
    if(result){(void)kfree(argv);(void)kfree(envp);return result;}
    dnl_address_space_t replacement={0};
    uint64_t new_stack=0,new_heap=0;
    result=process_build_exec_space(&replacement,image,image_size,segments,
                                    segment_count,entry,argv,envp,
                                    &new_stack,&new_heap);
    (void)kfree(argv);(void)kfree(envp);
    if(result)return result;
    dnl_thread_terminate_process(pid);
    const uint64_t irq_flags=irq_save();
    process_t *process=find_process(pid);
    if(!process||process->state!=PROCESS_RUNNING){
        irq_restore(irq_flags);vmm_address_space_destroy(&replacement);return -3;
    }
    vmm_activate_kernel();
    vmm_address_space_destroy(&process->address_space);
    process->address_space=replacement;
    replacement.root_physical=0;
    process->entry=entry;
    process->user_stack_top=new_stack;
    process->heap_base=new_heap;
    process->brk_current=new_heap;
    process->resume_context=0;
    if(vmm_address_space_activate(&process->address_space)!=0){
        irq_restore(irq_flags);
        for(;;)__asm__ volatile("cli; hlt");
    }
    irq_restore(irq_flags);
    frame->rcx=entry;
    frame->user_rsp=new_stack;
    frame->rax=0;
    frame->r11=0x202ull;
    dnl_vfs_close_on_exec(pid);
    return 0;
}

uint64_t process_brk(uint64_t requested) {
    const uint64_t pid = process_current_pid();
    const uint64_t irq_flags = irq_save();
    process_t *process = find_process(pid);
    if (!process || process->state != PROCESS_RUNNING || !process->heap_base) {
        irq_restore(irq_flags);
        return 0;
    }
    const uint64_t current = process->brk_current;
    if (!requested) {
        irq_restore(irq_flags);
        return current;
    }
    const uint64_t heap_limit =
        DNL_USER_VIRTUAL_LIMIT - 0x10000ull - 4u * DNL_PAGE_SIZE;
    if (requested < process->heap_base || requested > heap_limit) {
        irq_restore(irq_flags);
        return current;
    }
    if (requested > UINT64_MAX - (DNL_PAGE_SIZE - 1u)) {
        irq_restore(irq_flags);
        return current;
    }
    const uint64_t old_end =
        (current + DNL_PAGE_SIZE - 1u) & ~(DNL_PAGE_SIZE - 1u);
    const uint64_t new_end =
        (requested + DNL_PAGE_SIZE - 1u) & ~(DNL_PAGE_SIZE - 1u);
    const uint64_t old_length = old_end - process->heap_base;
    const uint64_t new_length = new_end - process->heap_base;
    if (old_length != new_length &&
        vmm_address_space_resize_region(&process->address_space,
            process->heap_base, old_length, new_length,
            DNL_VM_USER | DNL_VM_WRITABLE | DNL_VM_DEMAND_ZERO) != 0) {
        irq_restore(irq_flags);
        return current;
    }
    process->brk_current = requested;
    irq_restore(irq_flags);
    return requested;
}

int process_read_u32(uint64_t pid, uint64_t user_address, uint32_t *value) {
    if (!value)
        return -1;
    const uint64_t flags = irq_save();
    process_t *process = find_process(pid);
    if (!process || process->state != PROCESS_RUNNING) {
        irq_restore(flags);
        return -1;
    }
    const int result = copy_from_user(&process->address_space, value,
                                      user_address, sizeof(uint32_t));
    irq_restore(flags);
    return result;
}


dnl_address_space_t *process_get_address_space(uint64_t pid) {
    const uint64_t flags = irq_save();
    process_t *process = find_process(pid);
    dnl_address_space_t *space =
        process && process->state == PROCESS_RUNNING
            ? &process->address_space : 0;
    irq_restore(flags);
    return space;
}

dnl_handle_table_t *process_get_handle_table(uint64_t pid) {
    const uint64_t flags = irq_save();
    process_t *process = find_process(pid);
    dnl_handle_table_t *table =
        process && process->state == PROCESS_RUNNING
            ? &process->handles : 0;
    irq_restore(flags);
    return table;
}
