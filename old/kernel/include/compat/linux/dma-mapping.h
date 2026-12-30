#ifndef DNL_COMPAT_LINUX_DMA_MAPPING_H
#define DNL_COMPAT_LINUX_DMA_MAPPING_H

#include <stddef.h>
#include <stdint.h>
#include "mm/dma.h"
#include "compat/linux/device.h"

#ifndef DNL_LINUX_DMA_ADDR_T_DEFINED
#define DNL_LINUX_DMA_ADDR_T_DEFINED
typedef uint64_t dma_addr_t;
#endif
#ifndef DNL_LINUX_GFP_T_DEFINED
#define DNL_LINUX_GFP_T_DEFINED
typedef unsigned int gfp_t;
#endif

#define DMA_BIDIRECTIONAL DNL_DMA_BIDIRECTIONAL
#define DMA_TO_DEVICE DNL_DMA_TO_DEVICE
#define DMA_FROM_DEVICE DNL_DMA_FROM_DEVICE
#define DMA_NONE 3
static inline int dma_set_mask(struct device *device, uint64_t mask) {
    if (!device || !device->dma_mask || !mask) return -1;
    *device->dma_mask = mask;
    return 0;
}
static inline int dma_set_coherent_mask(struct device *device, uint64_t mask) {
    if (!device || !mask) return -1;
    device->coherent_dma_mask = mask;
    return 0;
}
static inline int dma_set_mask_and_coherent(struct device *device,
                                            uint64_t mask) {
    if (dma_set_mask(device, mask) != 0) return -1;
    return dma_set_coherent_mask(device, mask);
}


static inline uint64_t dnl_linux_device_streaming_dma_mask(
    struct device *device) {
    return device && device->dma_mask ? *device->dma_mask : 0;
}
static inline uint64_t dnl_linux_device_coherent_dma_mask(
    struct device *device) {
    if (!device) return 0;
    if (device->coherent_dma_mask) return device->coherent_dma_mask;
    return dnl_linux_device_streaming_dma_mask(device);
}

static inline void *dma_alloc_coherent(struct device *device, size_t size,
                                       dma_addr_t *handle, gfp_t flags) {
    (void)flags;
    const uint64_t mask = dnl_linux_device_coherent_dma_mask(device);
    if (!mask) return 0;
    return dnl_dma_alloc_coherent(size, 4096u, mask, handle);
}

static inline void dma_free_coherent(struct device *device, size_t size,
                                     void *cpu_address, dma_addr_t handle) {
    (void)device;
    (void)dnl_dma_free_coherent(cpu_address, size, handle);
}

static inline dma_addr_t dma_map_single(struct device *device, void *address,
                                        size_t size, int direction) {
    const uint64_t mask = dnl_linux_device_streaming_dma_mask(device);
    uint64_t handle = 0;
    if (!mask || direction < DMA_BIDIRECTIONAL ||
        direction > DMA_FROM_DEVICE ||
        dnl_dma_map_single(address, size, mask,
            (dnl_dma_direction_t)direction, &handle) != 0)
        return 0;
    return handle;
}

static inline int dma_mapping_error(struct device *device,
                                    dma_addr_t address) {
    (void)device;
    return address == 0;
}

static inline void dma_unmap_single(struct device *device,
                                    dma_addr_t handle, size_t size,
                                    int direction) {
    (void)device;
    if (direction >= DMA_BIDIRECTIONAL && direction <= DMA_FROM_DEVICE)
        (void)dnl_dma_unmap_single(handle, size,
                                  (dnl_dma_direction_t)direction);
}

static inline void dma_sync_single_for_cpu(struct device *device,
                                           dma_addr_t handle, size_t size,
                                           int direction) {
    (void)device;
    if (direction >= DMA_BIDIRECTIONAL && direction <= DMA_FROM_DEVICE)
        (void)dnl_dma_sync_single_for_cpu(handle, size,
                                         (dnl_dma_direction_t)direction);
}

static inline void dma_sync_single_for_device(struct device *device,
                                              dma_addr_t handle, size_t size,
                                              int direction) {
    (void)device;
    if (direction >= DMA_BIDIRECTIONAL && direction <= DMA_FROM_DEVICE)
        (void)dnl_dma_sync_single_for_device(handle, size,
                                            (dnl_dma_direction_t)direction);
}

#endif
