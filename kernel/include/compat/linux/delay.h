#ifndef DNL_COMPAT_LINUX_DELAY_H
#define DNL_COMPAT_LINUX_DELAY_H

#include "compat/linux/kernel.h"

/* Simple freestanding busy-wait delay helpers for compatibility drivers. */
static inline void udelay(unsigned long usecs) {
    for (unsigned long i = 0; i < usecs; ++i) {
        for (unsigned long j = 0; j < 100ul; ++j) {
            cpu_relax();
        }
    }
}

static inline void mdelay(unsigned long msecs) {
    for (unsigned long i = 0; i < msecs; ++i) {
        udelay(1000ul);
    }
}

static inline void msleep(unsigned int msecs) {
    mdelay((unsigned long)msecs);
}

#endif
