#include "sched/task.h"
#include "cpu/scheduler.h"
#include "cpu/local.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/apic.h"

static dnl_task_t tasks[DNL_TASK_MAX];
static dnl_task_t bootstrap_tasks[DNL_MAX_CPUS];
static dnl_task_t *current_tasks[DNL_MAX_CPUS];
static dnl_task_t *switching_tasks[DNL_MAX_CPUS];
static volatile uint32_t scheduler_lock;
static volatile uint32_t scheduler_ready;
static uint64_t next_task_id, tick_count, created_count, completed_count, reaped_count;
#define DNL_TASK_INDEX_NONE UINT32_MAX
typedef struct { uint32_t head, tail, count; } dnl_run_queue_t;
static dnl_run_queue_t run_queues[DNL_MAX_CPUS];

extern void dnl_x86_64_context_switch(uint64_t *old_stack, uint64_t new_stack);
extern uint8_t boot_stack_top[];

static uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    return flags;
}
static void irq_restore(uint64_t flags) {
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}
static void lock_scheduler(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    for (;;) {
        while (__atomic_load_n(&scheduler_lock, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&scheduler_lock, &expected, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}
static void unlock_scheduler(void) {
    __atomic_store_n(&scheduler_lock, 0u, __ATOMIC_RELEASE);
}
static uint32_t current_cpu(void) {
    const uint32_t id = cpu_local_current_id();
    return id < DNL_MAX_CPUS ? id : 0u;
}
static dnl_task_t *current_task(void) {
    return __atomic_load_n(&current_tasks[current_cpu()], __ATOMIC_ACQUIRE);
}

#define IA32_FS_BASE_MSR 0xC0000100u
static uint64_t read_fs_base(void) {
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(IA32_FS_BASE_MSR));
    return ((uint64_t)high << 32) | low;
}
static void write_fs_base(uint64_t value) {
    uint32_t low = (uint32_t)value, high = (uint32_t)(value >> 32);
    __asm__ volatile("wrmsr" : : "c"(IA32_FS_BASE_MSR), "a"(low), "d"(high));
}

static uint32_t task_index(const dnl_task_t *task) {
    const uintptr_t address = (uintptr_t)task;
    const uintptr_t begin = (uintptr_t)&tasks[0];
    const uintptr_t end = (uintptr_t)&tasks[DNL_TASK_MAX];
    if (address < begin || address >= end ||
        ((address - begin) % sizeof(tasks[0])) != 0)
        return DNL_TASK_INDEX_NONE;
    return (uint32_t)((address - begin) / sizeof(tasks[0]));
}

static void run_queue_remove(dnl_task_t *task) {
    const uint32_t index = task_index(task);
    if (index == DNL_TASK_INDEX_NONE || !task->queued ||
        task->cpu_id >= DNL_MAX_CPUS)
        return;
    dnl_run_queue_t *queue = &run_queues[task->cpu_id];
    if (task->run_prev != DNL_TASK_INDEX_NONE)
        tasks[task->run_prev].run_next = task->run_next;
    else
        queue->head = task->run_next;
    if (task->run_next != DNL_TASK_INDEX_NONE)
        tasks[task->run_next].run_prev = task->run_prev;
    else
        queue->tail = task->run_prev;
    if (queue->count)
        --queue->count;
    task->run_prev = task->run_next = DNL_TASK_INDEX_NONE;
    task->queued = 0;
}

static void run_queue_enqueue(dnl_task_t *task) {
    const uint32_t index = task_index(task);
    if (index == DNL_TASK_INDEX_NONE || task->queued ||
        task->state != DNL_TASK_READY || task->cpu_id >= DNL_MAX_CPUS)
        return;
    dnl_run_queue_t *queue = &run_queues[task->cpu_id];
    task->run_prev = queue->tail;
    task->run_next = DNL_TASK_INDEX_NONE;
    if (queue->tail != DNL_TASK_INDEX_NONE)
        tasks[queue->tail].run_next = index;
    else
        queue->head = index;
    queue->tail = index;
    ++queue->count;
    task->queued = 1;
}
static void request_reschedule(uint32_t cpu) {
    if (cpu >= DNL_MAX_CPUS || cpu == current_cpu())
        return;
    dnl_cpu_local_t *local = cpu_local_get(cpu);
    if (!local || !__atomic_load_n(&local->online, __ATOMIC_ACQUIRE))
        return;

    /* Coalesce requests while a reschedule IPI is already in flight. */
    if (__atomic_exchange_n(&local->reschedule_pending, 1u,
                            __ATOMIC_ACQ_REL) != 0u)
        return;
    if (lapic_send_ipi(local->apic_id, 0xf1u) != 0)
        __atomic_store_n(&local->reschedule_pending, 0u, __ATOMIC_RELEASE);
}
static void request_reschedule_all(void) {
    const uint64_t mask = cpu_local_online_mask();
    for (uint32_t cpu = 1; cpu < DNL_MAX_CPUS; ++cpu)
        if (mask & (1ull << cpu))
            request_reschedule(cpu);
}
static int is_current_task(const dnl_task_t *task) {
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        if (__atomic_load_n(&current_tasks[cpu], __ATOMIC_ACQUIRE) == task ||
            __atomic_load_n(&switching_tasks[cpu], __ATOMIC_ACQUIRE) == task)
            return 1;
    return 0;
}
static void reclaim_terminated_tasks(void) {
    for (uint32_t i = 0; i < DNL_TASK_MAX; ++i) {
        dnl_task_t *task = &tasks[i];
        if (task->state != DNL_TASK_TERMINATED || !task->stack_physical ||
            is_current_task(task))
            continue;
        if (pmm_free_page(task->stack_physical) != 0)
            continue;
        task->id = 0;
        task->stack_physical = 0;
        task->privilege_stack_top = 0;
        task->saved_stack_pointer = 0;
        task->fs_base = 0;
        task->address_space = 0;
        task->entry = 0;
        task->argument = 0;
        task->wake_deadline = 0;
        task->affinity = 0;
        task->cpu_id = 0;
        task->state = DNL_TASK_UNUSED;
        task->run_prev = task->run_next = DNL_TASK_INDEX_NONE;
        task->queued = 0;
        __atomic_add_fetch(&reaped_count, 1u, __ATOMIC_RELEASE);
    }
}
static dnl_task_t *choose_next(uint32_t cpu) {
    if (cpu >= DNL_MAX_CPUS)
        return 0;
    dnl_run_queue_t *queue = &run_queues[cpu];
    uint32_t selected = DNL_TASK_INDEX_NONE;
    uint8_t best_priority = 0;
    for (uint32_t index = queue->head; index != DNL_TASK_INDEX_NONE;
         index = tasks[index].run_next) {
        dnl_task_t *candidate = &tasks[index];
        if (selected == DNL_TASK_INDEX_NONE ||
            candidate->priority > best_priority) {
            selected = index;
            best_priority = candidate->priority;
        }
    }
    if (selected == DNL_TASK_INDEX_NONE)
        return &bootstrap_tasks[cpu];
    dnl_task_t *task = &tasks[selected];
    run_queue_remove(task);
    return task;
}

/* Reassign READY tasks toward the least-loaded CPU allowed by affinity. */
static void rebalance_ready_tasks(void) {
    uint32_t load[DNL_MAX_CPUS] = {0};
    const uint64_t online = cpu_local_online_mask();
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu) {
        dnl_task_t *current =
            __atomic_load_n(&current_tasks[cpu], __ATOMIC_ACQUIRE);
        if ((online & (1ull << cpu)) && current &&
            current != &bootstrap_tasks[cpu] &&
            current->state == DNL_TASK_RUNNING)
            ++load[cpu];
        load[cpu] += run_queues[cpu].count;
    }

    for (uint32_t i = 0; i < DNL_TASK_MAX; ++i) {
        dnl_task_t *task = &tasks[i];
        if (task->state != DNL_TASK_READY || !task->queued)
            continue;
        const uint64_t eligible = task->affinity & online;
        if (!eligible)
            continue;
        uint32_t best = DNL_MAX_CPUS;
        for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
            if ((eligible & (1ull << cpu)) &&
                (best == DNL_MAX_CPUS || load[cpu] < load[best]))
                best = cpu;
        const uint32_t old_cpu = task->cpu_id;
        if (best < DNL_MAX_CPUS && best != old_cpu &&
            load[old_cpu] > load[best] + 1u) {
            run_queue_remove(task);
            --load[old_cpu];
            task->cpu_id = (uint8_t)best;
            run_queue_enqueue(task);
            ++load[best];
        }
    }
}

/* The scheduler lock is held and local interrupts are disabled. */
static void switch_from_current(uint32_t cpu, uint64_t flags) {
    dnl_task_t *previous = __atomic_load_n(&current_tasks[cpu], __ATOMIC_ACQUIRE);
    dnl_task_t *next = choose_next(cpu);
    next->state = DNL_TASK_RUNNING;
    __atomic_store_n(&current_tasks[cpu], next, __ATOMIC_RELEASE);
    dnl_cpu_local_t *local = cpu_local_get(cpu);
    if (local)
        __atomic_store_n(&local->current_task, next, __ATOMIC_RELEASE);
    if (next != previous)
        __atomic_store_n(&switching_tasks[cpu], previous, __ATOMIC_RELEASE);
    unlock_scheduler();

    if (next != previous) {
        previous->fs_base = read_fs_base();
        write_fs_base(next->fs_base);
        const uint64_t kernel_stack_top = next->privilege_stack_top
            ? next->privilege_stack_top
            : (uint64_t)(uintptr_t)boot_stack_top;
        gdt_set_kernel_stack(kernel_stack_top);
        if (next->address_space) {
            if (vmm_address_space_activate(next->address_space) != 0)
                for (;;) __asm__ volatile("cli; hlt");
        } else {
            vmm_activate_kernel();
        }
        dnl_x86_64_context_switch(&previous->saved_stack_pointer,
                                  next->saved_stack_pointer);
    }
    irq_restore(flags);
}

void scheduler_init(void) {
    const uint64_t flags = irq_save();
    lock_scheduler();
    __atomic_store_n(&scheduler_ready, 0u, __ATOMIC_RELAXED);
    for (uint32_t i = 0; i < DNL_TASK_MAX; ++i) {
        tasks[i].state = DNL_TASK_UNUSED;
        tasks[i].run_prev = tasks[i].run_next = DNL_TASK_INDEX_NONE;
        tasks[i].queued = 0;
        tasks[i].stack_physical = 0;
        tasks[i].privilege_stack_top = 0;
        tasks[i].saved_stack_pointer = 0;
        tasks[i].fs_base = 0;
        tasks[i].address_space = 0;
        tasks[i].wake_deadline = 0;
        tasks[i].affinity = 0;
        tasks[i].cpu_id = 0;
    }
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu) {
        run_queues[cpu].head = run_queues[cpu].tail = DNL_TASK_INDEX_NONE;
        run_queues[cpu].count = 0;
        dnl_cpu_local_t *local = cpu_local_get(cpu);
        __atomic_store_n(&switching_tasks[cpu], 0, __ATOMIC_RELEASE);
        if (!(cpu_local_online_mask() & (1ull << cpu))) {
            __atomic_store_n(&current_tasks[cpu], 0, __ATOMIC_RELEASE);
            continue;
        }
        dnl_task_t *idle = &bootstrap_tasks[cpu];
        idle->id = 0;
        idle->state = DNL_TASK_RUNNING;
        idle->priority = DNL_TASK_PRIORITY_IDLE;
        idle->cpu_id = (uint8_t)cpu;
        idle->affinity = 1ull << cpu;
        idle->stack_physical = 0;
        idle->privilege_stack_top = cpu == 0
            ? (uint64_t)(uintptr_t)boot_stack_top
            : (local ? local->kernel_stack_top : 0);
        idle->saved_stack_pointer = 0;
        idle->fs_base = 0;
        idle->address_space = 0;
        idle->wake_deadline = 0;
        idle->entry = 0;
        idle->argument = 0;
        __atomic_store_n(&current_tasks[cpu], idle, __ATOMIC_RELEASE);
        if (local)
            __atomic_store_n(&local->current_task, idle, __ATOMIC_RELEASE);
    }
    next_task_id = 1;
    tick_count = created_count = completed_count = reaped_count = 0;
    unlock_scheduler();
    __atomic_store_n(&scheduler_ready, 1u, __ATOMIC_RELEASE);
    irq_restore(flags);
}

int scheduler_create_task(dnl_task_entry_t entry, void *argument,
                          uint8_t priority, uint64_t affinity) {
    if (!entry)
        return -1;
    const uint64_t allowed = affinity ? affinity : 1ull;
    const int cpu = cpu_scheduler_choose(allowed);
    if (cpu < 0 || cpu >= (int)DNL_MAX_CPUS)
        return -1;
    const uint64_t stack = pmm_alloc_page();
    if (!stack)
        return -1;

    const uint64_t flags = irq_save();
    lock_scheduler();
    int slot = -1;
    for (uint32_t i = 0; i < DNL_TASK_MAX; ++i)
        if (tasks[i].state == DNL_TASK_UNUSED) {
            slot = (int)i;
            break;
        }
    if (slot < 0) {
        unlock_scheduler();
        irq_restore(flags);
        (void)pmm_free_page(stack);
        return -1;
    }

    dnl_task_t *task = &tasks[slot];
    task->id = next_task_id++;
    task->state = DNL_TASK_READY;
    task->priority = priority;
    task->cpu_id = (uint8_t)cpu;
    task->affinity = allowed;
    task->stack_physical = stack;
    task->privilege_stack_top = stack + DNL_TASK_STACK_SIZE;
    task->address_space = 0;
    task->entry = entry;
    task->argument = argument;
    task->wake_deadline = 0;
    task->run_prev = task->run_next = DNL_TASK_INDEX_NONE;
    task->queued = 0;

    const uintptr_t top = (uintptr_t)stack + DNL_TASK_STACK_SIZE - sizeof(uint64_t);
    uint64_t *initial = (uint64_t *)top - 7;
    for (uint32_t i = 0; i < 6; ++i)
        initial[i] = 0;
    initial[6] = (uint64_t)(uintptr_t)scheduler_task_trampoline;
    task->saved_stack_pointer = (uint64_t)(uintptr_t)initial;
    task->fs_base = 0;
    run_queue_enqueue(task);
    __atomic_add_fetch(&created_count, 1u, __ATOMIC_RELEASE);
    const int id = (int)task->id;
    unlock_scheduler();
    irq_restore(flags);
    request_reschedule((uint32_t)cpu);
    return id;
}

void scheduler_tick(void) {
    const uint64_t flags = irq_save();
    const uint32_t cpu = current_cpu();
    lock_scheduler();
    __atomic_add_fetch(&tick_count, 1u, __ATOMIC_RELEASE);
    for (uint32_t i = 0; i < DNL_TASK_MAX; ++i) {
        dnl_task_t *task = &tasks[i];
        if (task->state == DNL_TASK_BLOCKED && task->wake_deadline &&
            tick_count >= task->wake_deadline)
            task->wake_deadline = 0, task->state = DNL_TASK_READY,
            run_queue_enqueue(task);
    }
    reclaim_terminated_tasks();
    rebalance_ready_tasks();
    dnl_task_t *current = __atomic_load_n(&current_tasks[cpu], __ATOMIC_ACQUIRE);
    if (current && current != &bootstrap_tasks[cpu] &&
        current->state == DNL_TASK_RUNNING) {
        current->state = DNL_TASK_READY;
        run_queue_enqueue(current);
    }
    request_reschedule_all();
    switch_from_current(cpu, flags);
}

int scheduler_block_current_deferred(void) {
    const uint64_t flags = irq_save();
    const uint32_t cpu = current_cpu();
    lock_scheduler();
    dnl_task_t *current = __atomic_load_n(&current_tasks[cpu], __ATOMIC_ACQUIRE);
    if (!current || current == &bootstrap_tasks[cpu] ||
        current->state != DNL_TASK_RUNNING) {
        unlock_scheduler();
        irq_restore(flags);
        return -1;
    }
    current->state = DNL_TASK_BLOCKED;
    current->wake_deadline = 0;
    unlock_scheduler();
    irq_restore(flags);
    return 0;
}

int scheduler_block_current(void) {
    const uint64_t flags = irq_save();
    const uint32_t cpu = current_cpu();
    lock_scheduler();
    dnl_task_t *current = __atomic_load_n(&current_tasks[cpu], __ATOMIC_ACQUIRE);
    if (!current || current == &bootstrap_tasks[cpu] ||
        current->state != DNL_TASK_RUNNING) {
        unlock_scheduler();
        irq_restore(flags);
        return -1;
    }
    current->state = DNL_TASK_BLOCKED;
    current->wake_deadline = 0;
    switch_from_current(cpu, flags);
    return 0;
}

int scheduler_wake(uint64_t task_id) {
    if (!task_id)
        return -1;
    const uint64_t flags = irq_save();
    lock_scheduler();
    for (uint32_t i = 0; i < DNL_TASK_MAX; ++i) {
        dnl_task_t *task = &tasks[i];
        if (task->id == task_id && task->state == DNL_TASK_BLOCKED &&
            task->wake_deadline == 0) {
            task->state = DNL_TASK_READY;
            run_queue_enqueue(task);
            const uint32_t cpu = task->cpu_id;
            unlock_scheduler();
            irq_restore(flags);
            request_reschedule(cpu);
            return 0;
        }
    }
    unlock_scheduler();
    irq_restore(flags);
    return -1;
}

int scheduler_sleep_ticks(uint64_t ticks) {
    if (!ticks) {
        scheduler_yield();
        return 0;
    }
    const uint64_t flags = irq_save();
    const uint32_t cpu = current_cpu();
    lock_scheduler();
    dnl_task_t *current = __atomic_load_n(&current_tasks[cpu], __ATOMIC_ACQUIRE);
    if (!current || current == &bootstrap_tasks[cpu] ||
        current->state != DNL_TASK_RUNNING) {
        unlock_scheduler();
        irq_restore(flags);
        return -1;
    }
    current->wake_deadline = __atomic_load_n(&tick_count, __ATOMIC_ACQUIRE) + ticks;
    current->state = DNL_TASK_BLOCKED;
    switch_from_current(cpu, flags);
    return 0;
}

void scheduler_yield(void) {
    const uint64_t flags = irq_save();
    const uint32_t cpu = current_cpu();
    lock_scheduler();
    dnl_task_t *current = __atomic_load_n(&current_tasks[cpu], __ATOMIC_ACQUIRE);
    if (current && current != &bootstrap_tasks[cpu] &&
        current->state == DNL_TASK_RUNNING) {
        current->state = DNL_TASK_READY;
        run_queue_enqueue(current);
    }
    switch_from_current(cpu, flags);
}


_Noreturn void scheduler_exit_current(void) {
    const uint64_t flags = irq_save();
    const uint32_t cpu = current_cpu();
    lock_scheduler();
    dnl_task_t *current =
        __atomic_load_n(&current_tasks[cpu], __ATOMIC_ACQUIRE);
    if (!current || current == &bootstrap_tasks[cpu] ||
        current->state != DNL_TASK_RUNNING) {
        unlock_scheduler();
        irq_restore(flags);
        for (;;) __asm__ volatile("cli; hlt");
    }
    current->state = DNL_TASK_TERMINATED;
    current->wake_deadline = 0;
    __atomic_add_fetch(&completed_count, 1u, __ATOMIC_RELEASE);
    switch_from_current(cpu, flags);
    for (;;) __asm__ volatile("cli; hlt");
}

uint64_t scheduler_current_id(void) {
    dnl_task_t *task = current_task();
    return task ? task->id : 0;
}
uint32_t scheduler_current_cpu_id(void) { return current_cpu(); }
uint64_t scheduler_ticks(void) { return __atomic_load_n(&tick_count, __ATOMIC_ACQUIRE); }
uint64_t scheduler_task_count(void) { return __atomic_load_n(&created_count, __ATOMIC_ACQUIRE); }
uint64_t scheduler_completed_count(void) { return __atomic_load_n(&completed_count, __ATOMIC_ACQUIRE); }
uint64_t scheduler_reaped_count(void) { return __atomic_load_n(&reaped_count, __ATOMIC_ACQUIRE); }

int scheduler_set_affinity(uint64_t task_id, uint64_t affinity) {
    if (!task_id || !affinity)
        return -1;
    const uint64_t eligible = affinity & cpu_local_online_mask();
    if (!eligible)
        return -1;

    const uint64_t flags = irq_save();
    lock_scheduler();
    dnl_task_t *target_task = 0;
    for (uint32_t i = 0; i < DNL_TASK_MAX; ++i)
        if (tasks[i].id == task_id) {
            target_task = &tasks[i];
            break;
        }
    if (!target_task ||
        (target_task->state != DNL_TASK_READY &&
         target_task->state != DNL_TASK_BLOCKED)) {
        unlock_scheduler();
        irq_restore(flags);
        return -1;
    }

    uint32_t load[DNL_MAX_CPUS] = {0};
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu) {
        dnl_task_t *current = __atomic_load_n(&current_tasks[cpu], __ATOMIC_ACQUIRE);
        if (current && current != &bootstrap_tasks[cpu] &&
            current->state == DNL_TASK_RUNNING)
            ++load[cpu];
    }
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        load[cpu] += run_queues[cpu].count;
    if (target_task->state == DNL_TASK_READY &&
        target_task->cpu_id < DNL_MAX_CPUS && load[target_task->cpu_id])
        --load[target_task->cpu_id];
    uint32_t target = DNL_MAX_CPUS;
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        if ((eligible & (1ull << cpu)) &&
            (target == DNL_MAX_CPUS || load[cpu] < load[target]))
            target = cpu;
    if (target == DNL_MAX_CPUS) {
        unlock_scheduler();
        irq_restore(flags);
        return -1;
    }

    const uint32_t old_cpu = target_task->cpu_id;
    if (target_task->state == DNL_TASK_READY)
        run_queue_remove(target_task);
    target_task->affinity = eligible;
    target_task->cpu_id = (uint8_t)target;
    if (target_task->state == DNL_TASK_READY)
        run_queue_enqueue(target_task);
    unlock_scheduler();
    irq_restore(flags);
    request_reschedule(old_cpu);
    request_reschedule(target);
    return 0;
}

int scheduler_configure_task(uint64_t task_id, dnl_address_space_t *space,
                             uint64_t kernel_stack_top) {
    if (!task_id || !kernel_stack_top || (kernel_stack_top & 0x0full) ||
        (space && !__atomic_load_n(&space->root_physical, __ATOMIC_ACQUIRE)))
        return -1;
    const uint64_t flags = irq_save();
    lock_scheduler();
    for (uint32_t i = 0; i < DNL_TASK_MAX; ++i) {
        dnl_task_t *task = &tasks[i];
        if (task->id != task_id)
            continue;
        if (task->state != DNL_TASK_READY) {
            unlock_scheduler();
            irq_restore(flags);
            return -1;
        }
        task->address_space = space;
        task->privilege_stack_top = kernel_stack_top;
        const uint32_t cpu = task->cpu_id;
        unlock_scheduler();
        irq_restore(flags);
        request_reschedule(cpu);
        return 0;
    }
    unlock_scheduler();
    irq_restore(flags);
    return -1;
}

int scheduler_terminate_task(uint64_t task_id) {
    if (!task_id)
        return -1;
    const uint64_t flags = irq_save();
    lock_scheduler();
    for (uint32_t i = 0; i < DNL_TASK_MAX; ++i) {
        dnl_task_t *task = &tasks[i];
        if (task->id != task_id)
            continue;
        if (task->state != DNL_TASK_READY &&
            task->state != DNL_TASK_BLOCKED &&
            task->state != DNL_TASK_RUNNING) {
            unlock_scheduler();
            irq_restore(flags);
            return -1;
        }
        if (task->state == DNL_TASK_RUNNING &&
            task->cpu_id == current_cpu()) {
            unlock_scheduler();
            irq_restore(flags);
            return -1;
        }
        if (task->state == DNL_TASK_READY)
            run_queue_remove(task);
        task->state = DNL_TASK_TERMINATED;
        task->wake_deadline = 0;
        __atomic_add_fetch(&completed_count, 1u, __ATOMIC_RELEASE);
        const uint32_t cpu = task->cpu_id;
        unlock_scheduler();
        irq_restore(flags);
        request_reschedule(cpu);
        return 0;
    }
    unlock_scheduler();
    irq_restore(flags);
    return -1;
}

int scheduler_task_stopped(uint64_t task_id) {
    if (!task_id)
        return 1;
    const uint64_t flags = irq_save();
    lock_scheduler();
    int stopped = 1;
    for (uint32_t i = 0; i < DNL_TASK_MAX; ++i) {
        dnl_task_t *task = &tasks[i];
        if (task->id != task_id)
            continue;
        stopped = task->state == DNL_TASK_TERMINATED &&
                  !is_current_task(task);
        break;
    }
    unlock_scheduler();
    irq_restore(flags);
    return stopped;
}

void scheduler_switch_complete(void) {
    const uint32_t cpu = current_cpu();
    if (cpu < DNL_MAX_CPUS)
        __atomic_store_n(&switching_tasks[cpu], 0, __ATOMIC_RELEASE);
}

void scheduler_ap_idle(void) {
    const uint32_t cpu = current_cpu();
    while (!__atomic_load_n(&scheduler_ready, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
    if (cpu == 0)
        return;
    for (;;) {
        scheduler_yield();
        __asm__ volatile("sti; hlt" ::: "memory");
    }
}

_Noreturn void scheduler_task_trampoline(void) {
    __asm__ volatile("sti" ::: "memory");
    dnl_task_t *task = current_task();
    if (task && task->entry)
        task->entry(task->argument);
    const uint64_t flags = irq_save();
    lock_scheduler();
    task = current_task();
    if (task && task->id && task->state == DNL_TASK_RUNNING) {
        task->state = DNL_TASK_TERMINATED;
        __atomic_add_fetch(&completed_count, 1u, __ATOMIC_RELEASE);
    }
    unlock_scheduler();
    irq_restore(flags);
    scheduler_yield();
    for (;;) __asm__ volatile("sti; hlt" ::: "memory");
}
