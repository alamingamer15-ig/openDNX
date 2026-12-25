#ifndef DNL_MM_HEAP_H
#define DNL_MM_HEAP_H

#include <stddef.h>
#include <stdint.h>

#define DNL_HEAP_ALIGNMENT 16u
#define DNL_HEAP_CAPACITY (32u * 1024u * 1024u)

void heap_init(void);
void *kmalloc(size_t size);
void *kcalloc(size_t count, size_t size);
void *krealloc(void *pointer, size_t size);
int kfree(void *pointer);
uint64_t heap_free_bytes(void);
uint64_t heap_used_bytes(void);

#endif
