#include "time/timer.h"
#include "sched/task.h"
#include "sync/spinlock.h"

static dnl_timer_t *timers[DNL_TIMER_MAX];
static dnl_spinlock_t timer_lock = DNL_SPINLOCK_INITIALIZER;

static void timer_object_destroy(dnl_kernel_object_t *object) {
    dnl_timer_t *timer = (dnl_timer_t *)object;
    const uint64_t flags = dnl_spin_lock_irqsave(&timer_lock);
    for (uint32_t i = 0; i < DNL_TIMER_MAX; ++i)
        if (timers[i] == timer) {
            timers[i] = 0;
            break;
        }
    timer->armed = 0;
    dnl_spin_unlock_irqrestore(&timer_lock, flags);
}

int dnl_timer_init(dnl_timer_t *timer) {
    if (!timer)
        return -1;
    dnl_object_init(&timer->object, DNL_OBJECT_TIMER, timer_object_destroy);
    timer->deadline = 0;
    timer->armed = 0;
    timer->expired = 0;
    wait_queue_init(&timer->waiters);
    const uint64_t flags = dnl_spin_lock_irqsave(&timer_lock);
    for (uint32_t i = 0; i < DNL_TIMER_MAX; ++i) {
        if (!timers[i]) {
            timers[i] = timer;
            dnl_spin_unlock_irqrestore(&timer_lock, flags);
            return 0;
        }
    }
    dnl_spin_unlock_irqrestore(&timer_lock, flags);
    return -1;
}

int dnl_timer_arm(dnl_timer_t *timer, uint64_t delay_ticks) {
    if (!timer || !delay_ticks)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&timer_lock);
    timer->deadline = scheduler_ticks() + delay_ticks;
    timer->expired = 0;
    timer->armed = 1;
    dnl_spin_unlock_irqrestore(&timer_lock, flags);
    return 0;
}

int dnl_timer_cancel(dnl_timer_t *timer) {
    if (!timer)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&timer_lock);
    timer->armed = 0;
    timer->expired = 0;
    (void)wait_queue_wake_all(&timer->waiters);
    dnl_spin_unlock_irqrestore(&timer_lock, flags);
    return 0;
}

int dnl_timer_wait(dnl_timer_t *timer) {
    if (!timer)
        return -1;
    for (;;) {
        const uint64_t flags = dnl_spin_lock_irqsave(&timer_lock);
        if (timer->expired) {
            dnl_spin_unlock_irqrestore(&timer_lock, flags);
            return 0;
        }
        if (!timer->armed) {
            dnl_spin_unlock_irqrestore(&timer_lock, flags);
            return -1;
        }
        const int result = wait_queue_prepare_sleep(&timer->waiters);
        dnl_spin_unlock_irqrestore(&timer_lock, flags);
        if (result != 0)
            return -1;
        scheduler_yield();
    }
}

void dnl_timer_tick(uint64_t now) {
    const uint64_t flags = dnl_spin_lock_irqsave(&timer_lock);
    for (uint32_t i = 0; i < DNL_TIMER_MAX; ++i) {
        dnl_timer_t *timer = timers[i];
        if (timer && timer->armed && now >= timer->deadline) {
            timer->armed = 0;
            timer->expired = 1;
            (void)wait_queue_wake_all(&timer->waiters);
        }
    }
    dnl_spin_unlock_irqrestore(&timer_lock, flags);
}
