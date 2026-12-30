#ifndef DNL_COMPAT_LINUX_SLAB_H
#define DNL_COMPAT_LINUX_SLAB_H

#include <stddef.h>
#include "mm/heap.h"
#include "compat/linux/gfp.h"

static inline void *dnl_linux_kmalloc(size_t size, gfp_t flags) {
    (void)flags;
    return kmalloc(size);
}
static inline void *dnl_linux_kzalloc(size_t size, gfp_t flags) {
    (void)flags;
    return kcalloc(1u, size);
}
static inline void *dnl_linux_kcalloc(size_t count, size_t size,
                                      gfp_t flags) {
    (void)flags;
    return kcalloc(count, size);
}

#define kmalloc(size, flags) dnl_linux_kmalloc((size), (flags))
#define kzalloc(size, flags) dnl_linux_kzalloc((size), (flags))
#define kcalloc(count, size, flags) dnl_linux_kcalloc((count), (size), (flags))

#endif
