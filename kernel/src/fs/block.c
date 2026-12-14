#include "fs/block.h"

/* All block-device front ends pass through these checks, so filesystem and
 * partition code share one overflow-safe LBA boundary policy. */
static int valid_device(const dnl_block_device_t *device) {
    if (!device || !device->ops || !device->ops->read ||
        !device->block_count)
        return 0;
    if (device->block_size < DNL_BLOCK_MIN_SIZE ||
        device->block_size > DNL_BLOCK_MAX_SIZE ||
        (device->block_size & (device->block_size - 1u)))
        return 0;
    return 1;
}

int dnl_block_device_init(dnl_block_device_t *device,
                          const dnl_block_ops_t *ops, void *context,
                          uint64_t block_count, uint32_t block_size,
                          uint32_t flags) {
    if (!device || !ops || !ops->read || !block_count ||
        block_size < DNL_BLOCK_MIN_SIZE ||
        block_size > DNL_BLOCK_MAX_SIZE ||
        (block_size & (block_size - 1u)) ||
        (flags & ~DNL_BLOCK_READ_ONLY))
        return -1;
    device->ops = ops;
    device->context = context;
    device->block_count = block_count;
    device->block_size = block_size;
    device->flags = flags;
    return 0;
}

int dnl_block_read(dnl_block_device_t *device, uint64_t first_lba,
                   uint32_t block_count, void *buffer) {
    if (!valid_device(device) || !buffer || !block_count ||
        first_lba >= device->block_count ||
        (uint64_t)block_count > device->block_count - first_lba)
        return -1;
    return device->ops->read(device->context, first_lba, block_count, buffer);
}

int dnl_block_write(dnl_block_device_t *device, uint64_t first_lba,
                    uint32_t block_count, const void *buffer) {
    if (!valid_device(device) || !buffer || !block_count ||
        (device->flags & DNL_BLOCK_READ_ONLY) || !device->ops->write ||
        first_lba >= device->block_count ||
        (uint64_t)block_count > device->block_count - first_lba)
        return -1;
    return device->ops->write(device->context, first_lba, block_count, buffer);
}

/* Devices without a volatile write cache may implement flush as a no-op.
 * A device that advertises a flush callback must report its real result. */
int dnl_block_flush(dnl_block_device_t *device) {
    if (!valid_device(device))
        return -1;
    if (!device->ops->flush)
        return 0;
    return device->ops->flush(device->context);
}
