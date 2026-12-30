#ifndef DNL_IPC_EVENT_H
#define DNL_IPC_EVENT_H
#include <stdint.h>
#include "kernel/object.h"
#include "sync/wait_queue.h"
#include "sync/spinlock.h"
typedef struct {
    dnl_kernel_object_t object;
    volatile uint32_t signaled;
    uint32_t manual_reset;
    dnl_wait_queue_t waiters;
    dnl_spinlock_t lock;
} dnl_event_t;
void dnl_event_init(dnl_event_t *event, int manual_reset, int initially_signaled);
int dnl_event_signal(dnl_event_t *event);
int dnl_event_reset(dnl_event_t *event);
int dnl_event_wait(dnl_event_t *event);
#endif
