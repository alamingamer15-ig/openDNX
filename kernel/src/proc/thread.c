#include "proc/thread.h"
#include "arch/x86_64/user_mode.h"
#include "cpu/local.h"

#include "proc/process.h"
#include "sched/task.h"
#include "mm/vmm.h"

typedef enum {
    THREAD_FREE = 0,
    THREAD_RUNNING,
    THREAD_EXITED
} thread_state_t;

typedef struct {
    uint64_t tid;
    uint64_t owner_pid;
    thread_state_t state;
    int exit_code;
    dnl_thread_entry_t entry;
    void *argument;
    dnl_x86_64_syscall_frame_t user_frame;
    uint8_t kernel_stack[8192] __attribute__((aligned(16)));
} thread_record_t;

extern void dnl_x86_64_enter_user_context(const dnl_x86_64_syscall_frame_t *frame);

static thread_record_t threads[DNL_THREAD_MAX];

static volatile uint32_t thread_lock_word;
static uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    for (;;) {
        while (__atomic_load_n(&thread_lock_word, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&thread_lock_word, &expected, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return flags;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}

static void irq_restore(uint64_t flags) {
    __atomic_store_n(&thread_lock_word, 0u, __ATOMIC_RELEASE);
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}

static thread_record_t *find_thread(uint64_t tid) {
    if (!tid) return 0;
    for (uint32_t i = 0; i < DNL_THREAD_MAX; ++i)
        if (threads[i].state != THREAD_FREE && threads[i].tid == tid)
            return &threads[i];
    return 0;
}

static void thread_trampoline(void *argument) {
    thread_record_t *thread = (thread_record_t *)argument;
    if (!thread || thread->state != THREAD_RUNNING || !thread->entry)
        return;
    thread->entry(thread->argument);
    const uint64_t flags = irq_save();
    if (thread->state == THREAD_RUNNING) {
        thread->exit_code = 0;
        thread->state = THREAD_EXITED;
    }
    irq_restore(flags);
}


static void thread_user_context_entry(void *argument) {
    const dnl_x86_64_syscall_frame_t *frame =
        (const dnl_x86_64_syscall_frame_t *)argument;
    if (!frame) return;
    dnl_x86_64_enter_user_context(frame);
}

int dnl_thread_create_user_context(uint64_t owner_pid,
                                   const dnl_x86_64_syscall_frame_t *frame,
                                   uint8_t priority, uint64_t *tid_out) {
    if (!owner_pid || !frame || !tid_out) return -1;
    dnl_address_space_t *space = process_get_address_space(owner_pid);
    if (!space) return -1;
    const uint64_t flags = irq_save();
    thread_record_t *thread = 0;
    for (uint32_t i=0;i<DNL_THREAD_MAX;i++)
        if (threads[i].state==THREAD_FREE) { thread=&threads[i]; break; }
    if (!thread) { irq_restore(flags); return -1; }
    thread->owner_pid=owner_pid;
    thread->state=THREAD_RUNNING;
    thread->exit_code=0;
    thread->user_frame=*frame;
    thread->entry=thread_user_context_entry;
    thread->argument=&thread->user_frame;
    const uint64_t affinity=1ull<<scheduler_current_cpu_id();
    const int task_id=scheduler_create_task(thread_trampoline,thread,priority,affinity);
    if(task_id<0 || scheduler_configure_task((uint64_t)task_id,space,
       (uint64_t)(uintptr_t)(thread->kernel_stack+sizeof(thread->kernel_stack)))!=0){
        if(task_id>0)(void)scheduler_terminate_task((uint64_t)task_id);
        thread->state=THREAD_FREE;thread->owner_pid=0;thread->entry=0;thread->argument=0;
        irq_restore(flags);return -1;
    }
    thread->tid=(uint64_t)task_id;*tid_out=thread->tid;
    if(scheduler_set_affinity((uint64_t)task_id,cpu_local_online_mask())!=0){
        *tid_out=0;(void)scheduler_terminate_task((uint64_t)task_id);
        thread->state=THREAD_FREE;thread->tid=0;thread->owner_pid=0;
        thread->entry=0;thread->argument=0;irq_restore(flags);return -1;
    }
    irq_restore(flags);return 0;
}

_Noreturn void dnl_thread_exit_current(int status) {
    const uint64_t tid=scheduler_current_id();
    const uint64_t flags=irq_save();
    thread_record_t *thread=find_thread(tid);
    if(thread){thread->exit_code=status;thread->state=THREAD_EXITED;}
    irq_restore(flags);
    scheduler_exit_current();
    __builtin_unreachable();
}

int dnl_thread_create(uint64_t owner_pid, dnl_thread_entry_t entry,
                      void *argument, uint8_t priority, uint64_t *tid_out) {
    if (!owner_pid || !entry || !tid_out) return -1;
    dnl_address_space_t *space = process_get_address_space(owner_pid);
    if (!space) return -1;

    const uint64_t flags = irq_save();
    thread_record_t *thread = 0;
    for (uint32_t i = 0; i < DNL_THREAD_MAX; ++i) {
        if (threads[i].state == THREAD_FREE) {
            thread = &threads[i];
            break;
        }
    }
    if (!thread) {
        irq_restore(flags);
        return -1;
    }

    thread->owner_pid = owner_pid;
    thread->state = THREAD_RUNNING;
    thread->exit_code = 0;
    thread->entry = entry;
    thread->argument = argument;

    /*
     * Keep the thread on the creator CPU until its address space and TID are
     * published. This prevents another CPU from running a half-configured
     * thread after it appears on a ready queue.
     */
    const uint64_t creator_affinity = 1ull << scheduler_current_cpu_id();
    const int task_id = scheduler_create_task(thread_trampoline, thread,
                                               priority, creator_affinity);
    if (task_id < 0 ||
        scheduler_configure_task((uint64_t)task_id, space,
            (uint64_t)(uintptr_t)(thread->kernel_stack +
                                  sizeof(thread->kernel_stack))) != 0) {
        if (task_id > 0) (void)scheduler_terminate_task((uint64_t)task_id);
        thread->state = THREAD_FREE;
        thread->owner_pid = 0;
        thread->entry = 0;
        thread->argument = 0;
        irq_restore(flags);
        return -1;
    }

    thread->tid = (uint64_t)task_id;
    *tid_out = thread->tid;
    if (scheduler_set_affinity((uint64_t)task_id,
                               cpu_local_online_mask()) != 0) {
        *tid_out = 0;
        (void)scheduler_terminate_task((uint64_t)task_id);
        thread->state = THREAD_FREE;
        thread->tid = 0;
        thread->owner_pid = 0;
        thread->entry = 0;
        thread->argument = 0;
        irq_restore(flags);
        return -1;
    }
    irq_restore(flags);
    return 0;
}

int dnl_thread_join(uint64_t tid, int *exit_code) {
    if (!tid || !exit_code || !scheduler_current_id() ||
        tid == scheduler_current_id())
        return -1;
    for (;;) {
        const uint64_t flags = irq_save();
        thread_record_t *thread = find_thread(tid);
        if (!thread) {
            irq_restore(flags);
            return -1;
        }
        if (thread->state == THREAD_EXITED) {
            const int result_code = thread->exit_code;
            irq_restore(flags);
            if (!scheduler_task_stopped(tid)) {
                if (scheduler_sleep_ticks(1u) != 0)
                    return -1;
                continue;
            }

            const uint64_t finish_flags = irq_save();
            thread = find_thread(tid);
            if (thread && thread->state == THREAD_EXITED) {
                *exit_code = result_code;
                thread->state = THREAD_FREE;
                thread->tid = 0;
                thread->owner_pid = 0;
                thread->entry = 0;
                thread->argument = 0;
                irq_restore(finish_flags);
                return 0;
            }
            irq_restore(finish_flags);
            continue;
        }
        irq_restore(flags);
        if (scheduler_sleep_ticks(1u) != 0)
            return -1;
    }
}

int dnl_thread_terminate(uint64_t tid) {
    const uint64_t flags = irq_save();
    thread_record_t *thread = find_thread(tid);
    if (!thread || thread->state != THREAD_RUNNING ||
        scheduler_terminate_task(tid) != 0) {
        irq_restore(flags);
        return -1;
    }
    thread->exit_code = -1;
    thread->state = THREAD_EXITED;
    irq_restore(flags);
    return 0;
}

void dnl_thread_terminate_process(uint64_t owner_pid) {
    if (!owner_pid)
        return;
    uint64_t tids[DNL_THREAD_MAX];
    uint32_t count = 0;
    const uint64_t flags = irq_save();
    for (uint32_t i = 0; i < DNL_THREAD_MAX; ++i) {
        thread_record_t *thread = &threads[i];
        if (thread->state == THREAD_FREE || thread->owner_pid != owner_pid)
            continue;
        thread->state = THREAD_EXITED;
        thread->exit_code = -1;
        if (thread->tid)
            tids[count++] = thread->tid;
    }
    irq_restore(flags);

    const uint64_t current = scheduler_current_id();
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t tid = tids[i];
        if (tid != current)
            (void)scheduler_terminate_task(tid);
        while (tid != current && !scheduler_task_stopped(tid))
            __asm__ volatile("pause");

        if (tid == current)
            continue;
        const uint64_t cleanup_flags = irq_save();
        thread_record_t *finished = find_thread(tid);
        if (finished && finished->owner_pid == owner_pid) {
            finished->state = THREAD_FREE;
            finished->tid = 0;
            finished->owner_pid = 0;
            finished->entry = 0;
            finished->argument = 0;
        }
        irq_restore(cleanup_flags);
    }
}

uint32_t dnl_thread_count(uint64_t owner_pid) {
    if (!owner_pid) return 0;
    uint32_t count = 0;
    const uint64_t flags = irq_save();
    for (uint32_t i = 0; i < DNL_THREAD_MAX; ++i)
        if (threads[i].state == THREAD_RUNNING &&
            threads[i].owner_pid == owner_pid)
            ++count;
    irq_restore(flags);
    return count;
}

uint64_t dnl_thread_owner_pid(uint64_t tid) {
    if (!tid) return 0;
    const uint64_t flags = irq_save();
    thread_record_t *thread = find_thread(tid);
    const uint64_t owner = thread ? thread->owner_pid : 0;
    irq_restore(flags);
    return owner;
}
