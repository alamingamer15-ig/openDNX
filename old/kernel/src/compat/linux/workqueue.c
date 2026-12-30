#include "compat/linux/workqueue.h"
#include "mm/heap.h"
#include "sched/task.h"
#include "cpu/scheduler.h"

#define DNL_WORKQUEUE_NAME_MAX 31u

static struct workqueue_struct system_workqueue;
static uint8_t system_workqueue_ready;

static uint64_t workqueue_lock(struct workqueue_struct *queue) {
    return dnl_spin_lock_irqsave(&queue->lock);
}
static void workqueue_unlock(struct workqueue_struct *queue, uint64_t flags) {
    dnl_spin_unlock_irqrestore(&queue->lock, flags);
}

void dnl_init_work(struct work_struct *work, work_func_t function) {
    if (!work) return;
    work->func = function;
    work->next = 0;
    work->queue = 0;
    work->pending = 0;
    work->running = 0;
    wait_queue_init(&work->waiters);
}

static void workqueue_worker(void *argument) {
    struct workqueue_struct *queue = (struct workqueue_struct *)argument;
    if (!queue) return;
    for (;;) {
        uint64_t flags = workqueue_lock(queue);
        while (!queue->head && !queue->stopping) {
            (void)wait_queue_prepare_sleep(&queue->wake_waiters);
            if (!queue->head && !queue->stopping) {
                workqueue_unlock(queue, flags);
                scheduler_yield();
                flags = workqueue_lock(queue);
            }
        }
        if (queue->stopping && !queue->head) {
            workqueue_unlock(queue, flags);
            return;
        }

        struct work_struct *work = queue->head;
        queue->head = work->next;
        if (!queue->head) queue->tail = 0;
        work->next = 0;
        __atomic_store_n(&work->pending, 0u, __ATOMIC_RELEASE);
        work->running = 1;
        ++queue->active;
        work_func_t function = work->func;
        workqueue_unlock(queue, flags);

        if (function) function(work);

        flags = workqueue_lock(queue);
        work->running = 0;
        if (queue->active) --queue->active;
        if (!__atomic_load_n(&work->pending, __ATOMIC_ACQUIRE))
            __atomic_store_n(&work->queue, 0, __ATOMIC_RELEASE);
        (void)wait_queue_wake_all(&work->waiters);
        if (!queue->head && !queue->active)
            (void)wait_queue_wake_all(&queue->flush_waiters);
        workqueue_unlock(queue, flags);
    }
}

static int workqueue_start(struct workqueue_struct *queue,
                           const char *name) {
    if (!queue) return -1;
    dnl_spinlock_init(&queue->lock);
    wait_queue_init(&queue->wake_waiters);
    wait_queue_init(&queue->flush_waiters);
    queue->head = 0;
    queue->tail = 0;
    queue->active = 0;
    queue->stopping = 0;
    queue->worker_tid = 0;
    size_t length = 0;
    if (name) while (length < DNL_WORKQUEUE_NAME_MAX && name[length]) {
        queue->name[length] = name[length];
        ++length;
    }
    queue->name[length] = 0;
    uint64_t affinity = cpu_scheduler_online_mask();
    if (!affinity) affinity = 1ull;
    const int tid = scheduler_create_task(workqueue_worker, queue,
                                          DNL_TASK_PRIORITY_NORMAL, affinity);
    if (tid <= 0) return -1;
    queue->worker_tid = (uint64_t)tid;
    return 0;
}

int dnl_workqueue_init(void) {
    if (system_workqueue_ready) return 0;
    if (workqueue_start(&system_workqueue, "system_wq") != 0)
        return -1;
    __atomic_store_n(&system_workqueue_ready, 1u, __ATOMIC_RELEASE);
    return 0;
}

struct workqueue_struct *alloc_workqueue(const char *name,
                                         unsigned int flags,
                                         int max_active, ...) {
    (void)flags;
    (void)max_active;
    struct workqueue_struct *queue =
        (struct workqueue_struct *)kcalloc(1u, sizeof(*queue));
    if (!queue) return 0;
    if (workqueue_start(queue, name) != 0) {
        (void)kfree(queue);
        return 0;
    }
    return queue;
}

struct workqueue_struct *create_singlethread_workqueue(const char *name) {
    return alloc_workqueue(name, 0u, 1);
}
struct workqueue_struct *create_workqueue(const char *name) {
    return alloc_workqueue(name, 0u, 1);
}

int queue_work(struct workqueue_struct *queue, struct work_struct *work) {
    if (!queue || !work || !work->func) return 0;
    const uint64_t flags = workqueue_lock(queue);
    struct workqueue_struct *owner =
        __atomic_load_n(&work->queue, __ATOMIC_ACQUIRE);
    if (queue->stopping ||
        __atomic_load_n(&work->pending, __ATOMIC_ACQUIRE) ||
        (owner && owner != queue)) {
        workqueue_unlock(queue, flags);
        return 0;
    }
    if (!owner) {
        struct workqueue_struct *expected = 0;
        if (!__atomic_compare_exchange_n(&work->queue, &expected, queue, 0,
                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) && expected != queue) {
            workqueue_unlock(queue, flags);
            return 0;
        }
    }
    __atomic_store_n(&work->pending, 1u, __ATOMIC_RELEASE);
    work->next = 0;
    if (queue->tail) queue->tail->next = work;
    else queue->head = work;
    queue->tail = work;
    (void)wait_queue_wake_one(&queue->wake_waiters);
    workqueue_unlock(queue, flags);
    return 1;
}

int schedule_work(struct work_struct *work) {
    /* Worker creation is process/boot-context work, never an IRQ-side action. */
    if (!__atomic_load_n(&system_workqueue_ready, __ATOMIC_ACQUIRE))
        return 0;
    return queue_work(&system_workqueue, work);
}

int flush_work(struct work_struct *work) {
    if (!work) return 0;
    int was_busy = 0;
    for (;;) {
        struct workqueue_struct *queue =
            __atomic_load_n(&work->queue, __ATOMIC_ACQUIRE);
        if (!queue) return was_busy;
        was_busy = 1;
        const uint64_t flags = workqueue_lock(queue);
        if (__atomic_load_n(&work->queue, __ATOMIC_ACQUIRE) != queue) {
            workqueue_unlock(queue, flags);
            continue;
        }
        if (!__atomic_load_n(&work->pending, __ATOMIC_ACQUIRE) &&
            !work->running) {
            __atomic_store_n(&work->queue, 0, __ATOMIC_RELEASE);
            workqueue_unlock(queue, flags);
            return was_busy;
        }
        (void)wait_queue_prepare_sleep(&work->waiters);
        workqueue_unlock(queue, flags);
        scheduler_yield();
    }
}

void flush_workqueue(struct workqueue_struct *queue) {
    if (!queue) return;
    for (;;) {
        const uint64_t flags = workqueue_lock(queue);
        if (!queue->head && !queue->active) {
            workqueue_unlock(queue, flags);
            return;
        }
        (void)wait_queue_prepare_sleep(&queue->flush_waiters);
        workqueue_unlock(queue, flags);
        scheduler_yield();
    }
}

int cancel_work_sync(struct work_struct *work) {
    if (!work) return 0;
    int cancelled = 0;
    for (;;) {
        struct workqueue_struct *queue =
            __atomic_load_n(&work->queue, __ATOMIC_ACQUIRE);
        if (!queue) return cancelled;
        const uint64_t flags = workqueue_lock(queue);
        if (__atomic_load_n(&work->queue, __ATOMIC_ACQUIRE) != queue) {
            workqueue_unlock(queue, flags);
            continue;
        }
        if (__atomic_load_n(&work->pending, __ATOMIC_ACQUIRE)) {
            struct work_struct *previous = 0;
            struct work_struct *cursor = queue->head;
            while (cursor && cursor != work) {
                previous = cursor;
                cursor = cursor->next;
            }
            if (cursor) {
                if (previous) previous->next = cursor->next;
                else queue->head = cursor->next;
                if (queue->tail == cursor) queue->tail = previous;
                cursor->next = 0;
                __atomic_store_n(&cursor->pending, 0u, __ATOMIC_RELEASE);
                cancelled = 1;
            }
        }
        if (!work->running &&
            !__atomic_load_n(&work->pending, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&work->queue, 0, __ATOMIC_RELEASE);
            (void)wait_queue_wake_all(&work->waiters);
            workqueue_unlock(queue, flags);
            return cancelled;
        }
        (void)wait_queue_prepare_sleep(&work->waiters);
        workqueue_unlock(queue, flags);
        scheduler_yield();
    }
}

int work_pending(const struct work_struct *work) {
    return work ? __atomic_load_n(&work->pending, __ATOMIC_ACQUIRE) != 0u : 0;
}

void flush_scheduled_work(void) {
    if (__atomic_load_n(&system_workqueue_ready, __ATOMIC_ACQUIRE))
        flush_workqueue(&system_workqueue);
}

void destroy_workqueue(struct workqueue_struct *queue) {
    if (!queue || queue == &system_workqueue) return;
    flush_workqueue(queue);
    const uint64_t flags = workqueue_lock(queue);
    queue->stopping = 1u;
    (void)wait_queue_wake_all(&queue->wake_waiters);
    workqueue_unlock(queue, flags);
    while (!scheduler_task_stopped(queue->worker_tid)) {
        if (scheduler_sleep_ticks(1u) != 0)
            scheduler_yield();
    }
    (void)kfree(queue);
}
