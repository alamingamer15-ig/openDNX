#ifndef DNL_SYNC_WAIT_QUEUE_H
#define DNL_SYNC_WAIT_QUEUE_H

#include <stdint.h>
#include "sync/spinlock.h"

#define DNL_WAIT_QUEUE_CAPACITY 16u

typedef struct {
    uint64_t task_ids[DNL_WAIT_QUEUE_CAPACITY];
    uint32_t head;
    uint32_t count;
    dnl_spinlock_t lock;
} dnl_wait_queue_t;

void wait_queue_init(dnl_wait_queue_t *queue);
int wait_queue_prepare_sleep(dnl_wait_queue_t *queue);
int wait_queue_sleep(dnl_wait_queue_t *queue);
int wait_queue_wake_one(dnl_wait_queue_t *queue);
uint32_t wait_queue_wake_all(dnl_wait_queue_t *queue);

#endif
