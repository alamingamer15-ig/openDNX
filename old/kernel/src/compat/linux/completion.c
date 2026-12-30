#include "compat/linux/completion.h"
#include "sched/task.h"

void init_completion(struct completion *completion) {
    if (!completion) return;
    dnl_spinlock_init(&completion->lock);
    wait_queue_init(&completion->wait);
    completion->done = 0u;
}

void reinit_completion(struct completion *completion) {
    if (!completion) return;
    const uint64_t flags = dnl_spin_lock_irqsave(&completion->lock);
    completion->done = 0u;
    dnl_spin_unlock_irqrestore(&completion->lock, flags);
}

void complete(struct completion *completion) {
    if (!completion) return;
    const uint64_t flags = dnl_spin_lock_irqsave(&completion->lock);
    if (completion->done != UINT32_MAX)
        ++completion->done;
    (void)wait_queue_wake_one(&completion->wait);
    dnl_spin_unlock_irqrestore(&completion->lock, flags);
}

void complete_all(struct completion *completion) {
    if (!completion) return;
    const uint64_t flags = dnl_spin_lock_irqsave(&completion->lock);
    completion->done = UINT32_MAX;
    (void)wait_queue_wake_all(&completion->wait);
    dnl_spin_unlock_irqrestore(&completion->lock, flags);
}

void wait_for_completion(struct completion *completion) {
    if (!completion) return;
    for (;;) {
        const uint64_t flags = dnl_spin_lock_irqsave(&completion->lock);
        if (completion->done) {
            if (completion->done != UINT32_MAX)
                --completion->done;
            dnl_spin_unlock_irqrestore(&completion->lock, flags);
            return;
        }
        (void)wait_queue_prepare_sleep(&completion->wait);
        dnl_spin_unlock_irqrestore(&completion->lock, flags);
        scheduler_yield();
    }
}

int try_wait_for_completion(struct completion *completion) {
    if (!completion) return 0;
    const uint64_t flags = dnl_spin_lock_irqsave(&completion->lock);
    const int available = completion->done != 0u;
    if (available && completion->done != UINT32_MAX)
        --completion->done;
    dnl_spin_unlock_irqrestore(&completion->lock, flags);
    return available;
}

int completion_done(struct completion *completion) {
    if (!completion) return 0;
    const uint64_t flags = dnl_spin_lock_irqsave(&completion->lock);
    const int done = completion->done != 0u;
    dnl_spin_unlock_irqrestore(&completion->lock, flags);
    return done;
}
