#ifndef DNL_FS_PARTITION_H
#define DNL_FS_PARTITION_H

#include <stdint.h>
#include "fs/block.h"

#define DNL_PARTITION_MAX 128u

typedef enum {
    DNL_PARTITION_MBR = 1,
    DNL_PARTITION_GPT = 2
} dnl_partition_table_t;

typedef struct {
    uint64_t first_lba;
    uint64_t block_count;
    uint8_t type;
    uint8_t table;
    uint8_t bootable;
    uint8_t reserved;
    uint8_t type_guid[16];
    uint8_t unique_guid[16];
} dnl_partition_t;

typedef struct {
    dnl_partition_t entries[DNL_PARTITION_MAX];
    uint32_t count;
    dnl_partition_table_t table;
} dnl_partition_list_t;

int dnl_partition_scan(dnl_block_device_t *device,
                       dnl_partition_list_t *partitions);

/* Construct a bounded block-device view for a discovered partition. */
int dnl_partition_device_init(dnl_block_device_t *disk,
                              const dnl_partition_list_t *partitions,
                              uint32_t index, dnl_block_device_t *out);

#endif
