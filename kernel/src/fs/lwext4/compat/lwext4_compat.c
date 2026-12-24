#include "mm/heap.h"
#include <stddef.h>
#include <stdint.h>

void *ext4_user_malloc(size_t size) {
    return kmalloc(size ? size : 1u);
}

void *ext4_user_calloc(size_t num, size_t size) {
    return kcalloc(num ? num : 1u, size ? size : 1u);
}

void *ext4_user_realloc(void *ptr, size_t size) {
    return krealloc(ptr, size ? size : 1u);
}

void ext4_user_free(void *ptr) {
    if (ptr)
        (void)kfree(ptr);
}

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    for (size_t i = 0; i < n; i++)
        d[i] = s[i];
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    if (d == s || n == 0u)
        return dst;
    if (d < s) {
        for (size_t i = 0; i < n; i++)
            d[i] = s[i];
    } else {
        for (size_t i = n; i > 0u; i--)
            d[i - 1u] = s[i - 1u];
    }
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = dst;
    uint8_t v = (uint8_t)c;
    for (size_t i = 0; i < n; i++)
        d[i] = v;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = a;
    const uint8_t *pb = b;
    for (size_t i = 0; i < n; i++) {
        if (pa[i] != pb[i])
            return (int)pa[i] - (int)pb[i];
    }
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0u;
    while (s && s[n])
        n++;
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] || a[i] == '\0')
            return (int)(uint8_t)a[i] - (int)(uint8_t)b[i];
    }
    return 0;
}

char *strcpy(char *dst, const char *src) {
    size_t i = 0u;
    while (src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0u;
    for (; i < n && src[i]; i++)
        dst[i] = src[i];
    for (; i < n; i++)
        dst[i] = '\0';
    return dst;
}

char *strchr(const char *s, int c) {
    char target = (char)c;
    while (*s) {
        if (*s == target)
            return (char *)s;
        s++;
    }
    return target == '\0' ? (char *)s : (char *)0;
}

char *strrchr(const char *s, int c) {
    char target = (char)c;
    const char *last = (const char *)0;
    while (*s) {
        if (*s == target)
            last = s;
        s++;
    }
    if (target == '\0')
        return (char *)s;
    return (char *)last;
}

static void swap_bytes(uint8_t *a, uint8_t *b, size_t size) {
    for (size_t i = 0; i < size; i++) {
        uint8_t tmp = a[i];
        a[i] = b[i];
        b[i] = tmp;
    }
}

/* Non-recursive heapsort to avoid deep recursion on kernel stacks. */
void qsort(void *base, size_t nmemb, size_t size,
           int (*compar)(const void *, const void *)) {
    uint8_t *arr = (uint8_t *)base;
    if (!arr || !compar || size == 0u || nmemb < 2u)
        return;

    /* Build max-heap */
    for (size_t start = nmemb / 2u; start > 0u; start--) {
        size_t root = start - 1u;
        for (;;) {
            size_t left = 2u * root + 1u;
            if (left >= nmemb)
                break;
            size_t largest = left;
            size_t right = left + 1u;
            if (right < nmemb &&
                compar(arr + right * size, arr + left * size) > 0) {
                largest = right;
            }
            if (compar(arr + root * size, arr + largest * size) >= 0)
                break;
            swap_bytes(arr + root * size, arr + largest * size, size);
            root = largest;
        }
    }

    /* Extract elements from heap */
    for (size_t end = nmemb; end > 1u; end--) {
        size_t last = end - 1u;
        swap_bytes(arr, arr + last * size, size);
        size_t root = 0u;
        for (;;) {
            size_t left = 2u * root + 1u;
            if (left >= last)
                break;
            size_t largest = left;
            size_t right = left + 1u;
            if (right < last &&
                compar(arr + right * size, arr + left * size) > 0) {
                largest = right;
            }
            if (compar(arr + root * size, arr + largest * size) >= 0)
                break;
            swap_bytes(arr + root * size, arr + largest * size, size);
            root = largest;
        }
    }
}
