#include "sync/mutex.h"
#include "sched/task.h"

void mutex_init(dnl_mutex_t *mutex) {
    if (!mutex)
        return;
    mutex->locked = 0;
    dnl_spinlock_init(&mutex->guard);
    wait_queue_init(&mutex->waiters);
}

void mutex_lock(dnl_mutex_t *mutex) {
    if (!mutex)
        return;
    for (;;) {
        const uint64_t flags = dnl_spin_lock_irqsave(&mutex->guard);
        if (!mutex->locked) {
            mutex->locked = 1;
            dnl_spin_unlock_irqrestore(&mutex->guard, flags);
            return;
        }
        const int result = wait_queue_prepare_sleep(&mutex->waiters);
        dnl_spin_unlock_irqrestore(&mutex->guard, flags);
        if (result != 0) {
            __asm__ volatile("pause");
            continue;
        }
        scheduler_yield();
    }
}

void mutex_unlock(dnl_mutex_t *mutex) {
    if (!mutex)
        return;
    const uint64_t flags = dnl_spin_lock_irqsave(&mutex->guard);
    mutex->locked = 0;
    (void)wait_queue_wake_one(&mutex->waiters);
    dnl_spin_unlock_irqrestore(&mutex->guard, flags);
}
