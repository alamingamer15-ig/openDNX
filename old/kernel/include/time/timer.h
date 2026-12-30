#ifndef DNL_TIME_TIMER_H
#define DNL_TIME_TIMER_H
#include <stdint.h>
#include "kernel/object.h"
#include "sync/wait_queue.h"
#define DNL_TIMER_MAX 64u
typedef struct { dnl_kernel_object_t object; uint64_t deadline; uint32_t armed; uint32_t expired; dnl_wait_queue_t waiters; } dnl_timer_t;
int dnl_timer_init(dnl_timer_t *timer);
int dnl_timer_arm(dnl_timer_t *timer,uint64_t delay_ticks);
int dnl_timer_cancel(dnl_timer_t *timer);
int dnl_timer_wait(dnl_timer_t *timer);
void dnl_timer_tick(uint64_t now);
#endif
