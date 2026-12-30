#ifndef DNL_LWEXT4_COMPAT_STDIO_H
#define DNL_LWEXT4_COMPAT_STDIO_H

#include <stddef.h>

static inline int printf(const char *fmt, ...) { (void)fmt; return 0; }
static inline int fflush(void *stream) { (void)stream; return 0; }
#define stdout ((void *)0)
#define stderr ((void *)0)

#endif
