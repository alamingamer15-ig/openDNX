#include "ipc/event.h"
#include "sched/task.h"

void dnl_event_init(dnl_event_t *event, int manual_reset, int initially_signaled) {
    if (!event)
        return;
    dnl_object_init(&event->object, DNL_OBJECT_EVENT, 0);
    event->signaled = initially_signaled ? 1u : 0u;
    event->manual_reset = manual_reset ? 1u : 0u;
    dnl_spinlock_init(&event->lock);
    wait_queue_init(&event->waiters);
}

int dnl_event_signal(dnl_event_t *event) {
    if (!event)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&event->lock);
    event->signaled = 1u;
    if (event->manual_reset)
        (void)wait_queue_wake_all(&event->waiters);
    else
        (void)wait_queue_wake_one(&event->waiters);
    dnl_spin_unlock_irqrestore(&event->lock, flags);
    return 0;
}

int dnl_event_reset(dnl_event_t *event) {
    if (!event)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&event->lock);
    event->signaled = 0u;
    dnl_spin_unlock_irqrestore(&event->lock, flags);
    return 0;
}

int dnl_event_wait(dnl_event_t *event) {
    if (!event)
        return -1;
    for (;;) {
        const uint64_t flags = dnl_spin_lock_irqsave(&event->lock);
        if (event->signaled) {
            if (!event->manual_reset)
                event->signaled = 0u;
            dnl_spin_unlock_irqrestore(&event->lock, flags);
            return 0;
        }
        const int result = wait_queue_prepare_sleep(&event->waiters);
        dnl_spin_unlock_irqrestore(&event->lock, flags);
        if (result != 0)
            return -1;
        scheduler_yield();
    }
}
