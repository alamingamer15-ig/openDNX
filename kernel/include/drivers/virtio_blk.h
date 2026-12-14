#ifndef DNL_DRIVERS_VIRTIO_BLK_H
#define DNL_DRIVERS_VIRTIO_BLK_H
#include "fs/block.h"
/* Transitional (legacy PCI transport) VirtIO block device. */
int dnl_virtio_blk_init(void);
dnl_block_device_t *dnl_virtio_blk_device(void);
#endif
