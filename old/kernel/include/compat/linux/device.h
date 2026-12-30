#ifndef DNL_COMPAT_LINUX_DEVICE_H
#define DNL_COMPAT_LINUX_DEVICE_H

#include <stdint.h>

/*
 * Minimal device object used by the initial DMA and PCI compatibility layer.
 * This is not binary-compatible with Linux struct device.
 */
struct device {
    struct device *parent;
    void *driver_data;
    uint64_t *dma_mask;
    uint64_t coherent_dma_mask;
};

static inline void *dev_get_drvdata(const struct device *device) {
    return device ? device->driver_data : 0;
}
static inline void dev_set_drvdata(struct device *device, void *data) {
    if (device) device->driver_data = data;
}

#endif
