#ifndef DNL_LWEXT4_COMPAT_STDLIB_H
#define DNL_LWEXT4_COMPAT_STDLIB_H

#include <stddef.h>

void *ext4_user_malloc(size_t size);
void *ext4_user_calloc(size_t num, size_t size);
void *ext4_user_realloc(void *ptr, size_t size);
void ext4_user_free(void *ptr);

static inline void *malloc(size_t size) { return ext4_user_malloc(size); }
static inline void *calloc(size_t num, size_t size) { return ext4_user_calloc(num, size); }
static inline void *realloc(void *ptr, size_t size) { return ext4_user_realloc(ptr, size); }
static inline void free(void *ptr) { ext4_user_free(ptr); }

void qsort(void *base, size_t nmemb, size_t size, int (*compar)(const void *, const void *));

#endif
