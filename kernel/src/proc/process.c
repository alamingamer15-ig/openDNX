#include "proc/process.h"

#include "arch/x86_64/user_mode.h"
#include "arch/x86_64/syscall.h"
#include "mm/pmm.h"
#include "mm/uaccess.h"
#include "mm/vmm.h"
#include "sched/task.h"
#include "kernel/object.h"
#include "proc/thread.h"
#include "cpu/local.h"
#include "fs/vfs.h"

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
    return dnl_vfs_process_init(DNL_PROCESS_KERNEL_PID);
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

    /* Minimal SysV AMD64 initial stack: argc, argv NULL, envp NULL, AT_NULL pair. */
    const uint64_t initial_stack = stack_top - 6u * sizeof(uint64_t);
    const uint64_t stack_physical =
        vmm_address_space_translate(&process->address_space, initial_stack);
    if (!stack_physical) {
        vmm_address_space_destroy(&process->address_space);
        clear_process(process);
        irq_restore(irq_flags);
        return -1;
    }
    volatile uint64_t *stack_words =
        (volatile uint64_t *)(uintptr_t)stack_physical;
    for (uint32_t i = 0; i < 6u; ++i)
        stack_words[i] = 0;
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

    const uint64_t flags = irq_save();
    process_t *process = find_process(pid);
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
