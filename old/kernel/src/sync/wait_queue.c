#include "sync/wait_queue.h"
#include "sched/task.h"

void wait_queue_init(dnl_wait_queue_t *queue) {
    if (!queue)
        return;
    dnl_spinlock_init(&queue->lock);
    queue->head = 0;
    queue->count = 0;
}

int wait_queue_prepare_sleep(dnl_wait_queue_t *queue) {
    if (!queue)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&queue->lock);
    const uint64_t id = scheduler_current_id();
    if (!id || queue->count >= DNL_WAIT_QUEUE_CAPACITY) {
        dnl_spin_unlock_irqrestore(&queue->lock, flags);
        return -1;
    }
    const uint32_t tail =
        (queue->head + queue->count) % DNL_WAIT_QUEUE_CAPACITY;
    queue->task_ids[tail] = id;
    ++queue->count;
    const int result = scheduler_block_current_deferred();
    if (result != 0)
        --queue->count;
    dnl_spin_unlock_irqrestore(&queue->lock, flags);
    return result;
}

int wait_queue_sleep(dnl_wait_queue_t *queue) {
    if (wait_queue_prepare_sleep(queue) != 0)
        return -1;
    scheduler_yield();
    return 0;
}

int wait_queue_wake_one(dnl_wait_queue_t *queue) {
    if (!queue)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&queue->lock);
    while (queue->count) {
        const uint64_t id = queue->task_ids[queue->head];
        queue->head = (queue->head + 1u) % DNL_WAIT_QUEUE_CAPACITY;
        --queue->count;
        if (scheduler_wake(id) == 0) {
            dnl_spin_unlock_irqrestore(&queue->lock, flags);
            return 0;
        }
    }
    dnl_spin_unlock_irqrestore(&queue->lock, flags);
    return -1;
}

uint32_t wait_queue_wake_all(dnl_wait_queue_t *queue) {
    if (!queue)
        return 0;
    uint32_t woken = 0;
    while (wait_queue_wake_one(queue) == 0)
        ++woken;
    return woken;
}
