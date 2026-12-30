#ifndef DNL_COMPAT_LINUX_COMPLETION_H
#define DNL_COMPAT_LINUX_COMPLETION_H

#include <stdint.h>
#include "sync/spinlock.h"
#include "sync/wait_queue.h"

struct completion {
    dnl_spinlock_t lock;
    dnl_wait_queue_t wait;
    uint32_t done;
};

#define COMPLETION_INITIALIZER(name) { \
    .lock = DNL_SPINLOCK_INITIALIZER, \
    .wait = { .lock = DNL_SPINLOCK_INITIALIZER }, .done = 0u \
}
#define DECLARE_COMPLETION(name) \
    struct completion name = COMPLETION_INITIALIZER(name)

void init_completion(struct completion *completion);
void reinit_completion(struct completion *completion);
void complete(struct completion *completion);
void complete_all(struct completion *completion);
void wait_for_completion(struct completion *completion);
int try_wait_for_completion(struct completion *completion);
int completion_done(struct completion *completion);

#endif
