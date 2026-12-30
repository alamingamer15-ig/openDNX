#ifndef DNL_COMPAT_LINUX_STRING_H
#define DNL_COMPAT_LINUX_STRING_H

#include <stddef.h>
#include <stdint.h>

static inline void *dnl_compat_memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    uint8_t v = (uint8_t)c;
    for (size_t i = 0; i < n; ++i) d[i] = v;
    return dst;
}

static inline void *dnl_compat_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

static inline size_t dnl_compat_strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) ++n;
    return n;
}

static inline int dnl_compat_strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

#define memset  dnl_compat_memset
#define memcpy  dnl_compat_memcpy
#define strlen  dnl_compat_strlen
#define strcmp  dnl_compat_strcmp

#endif
