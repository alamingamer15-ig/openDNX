#ifndef DNL_SYNC_MUTEX_H
#define DNL_SYNC_MUTEX_H

#include <stdint.h>
#include "sync/wait_queue.h"
#include "sync/spinlock.h"

typedef struct {
    uint32_t locked;
    dnl_wait_queue_t waiters;
    dnl_spinlock_t guard;
} dnl_mutex_t;

void mutex_init(dnl_mutex_t *mutex);
void mutex_lock(dnl_mutex_t *mutex);
void mutex_unlock(dnl_mutex_t *mutex);

#endif
