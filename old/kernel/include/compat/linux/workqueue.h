#ifndef DNL_COMPAT_LINUX_WORKQUEUE_H
#define DNL_COMPAT_LINUX_WORKQUEUE_H

#include <stdint.h>

#define WQ_UNBOUND 0x0001u
#define WQ_MEM_RECLAIM 0x0002u
#define WQ_HIGHPRI 0x0004u
#define WQ_FREEZABLE 0x0008u
#define WQ_CPU_INTENSIVE 0x0010u
#include "sync/spinlock.h"
#include "sync/wait_queue.h"

struct work_struct;
typedef void (*work_func_t)(struct work_struct *work);

struct work_struct {
    work_func_t func;
    struct work_struct *next;
    struct workqueue_struct *queue;
    dnl_wait_queue_t waiters;
    uint8_t pending;
    uint8_t running;
};

struct workqueue_struct {
    dnl_spinlock_t lock;
    dnl_wait_queue_t wake_waiters;
    dnl_wait_queue_t flush_waiters;
    struct work_struct *head;
    struct work_struct *tail;
    uint64_t worker_tid;
    uint32_t active;
    uint8_t stopping;
    char name[32];
};

int dnl_workqueue_init(void);
void dnl_init_work(struct work_struct *work, work_func_t function);
#define INIT_WORK(work, function) dnl_init_work((work), (function))
#define DECLARE_WORK(name, function) \
    struct work_struct name = { .func = (function), \
        .waiters = { .lock = DNL_SPINLOCK_INITIALIZER } }

struct workqueue_struct *alloc_workqueue(const char *name,
                                         unsigned int flags,
                                         int max_active, ...);
struct workqueue_struct *create_singlethread_workqueue(const char *name);
struct workqueue_struct *create_workqueue(const char *name);
void destroy_workqueue(struct workqueue_struct *workqueue);
int queue_work(struct workqueue_struct *workqueue, struct work_struct *work);
int schedule_work(struct work_struct *work);
int flush_work(struct work_struct *work);
void flush_workqueue(struct workqueue_struct *workqueue);
int cancel_work_sync(struct work_struct *work);
int work_pending(const struct work_struct *work);
void flush_scheduled_work(void);

#endif
