#ifndef DNL_FS_BLOCK_H
#define DNL_FS_BLOCK_H

#include <stdint.h>
#include <stddef.h>

#define DNL_BLOCK_MIN_SIZE 512u
#define DNL_BLOCK_MAX_SIZE 4096u

typedef struct dnl_block_device dnl_block_device_t;

typedef struct {
    int (*read)(void *context, uint64_t first_lba, uint32_t block_count,
                void *buffer);
    int (*write)(void *context, uint64_t first_lba, uint32_t block_count,
                 const void *buffer);
    int (*flush)(void *context);
} dnl_block_ops_t;

struct dnl_block_device {
    const dnl_block_ops_t *ops;
    void *context;
    uint64_t block_count;
    uint32_t block_size;
    uint32_t flags;
};

#define DNL_BLOCK_READ_ONLY 0x1u

int dnl_block_device_init(dnl_block_device_t *device,
                          const dnl_block_ops_t *ops, void *context,
                          uint64_t block_count, uint32_t block_size,
                          uint32_t flags);
int dnl_block_read(dnl_block_device_t *device, uint64_t first_lba,
                   uint32_t block_count, void *buffer);
int dnl_block_write(dnl_block_device_t *device, uint64_t first_lba,
                    uint32_t block_count, const void *buffer);
int dnl_block_flush(dnl_block_device_t *device);

#endif
