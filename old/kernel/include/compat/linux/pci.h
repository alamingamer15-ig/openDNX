#ifndef DNL_COMPAT_LINUX_PCI_H
#define DNL_COMPAT_LINUX_PCI_H

#include <stdint.h>
#include "arch/x86_64/pci.h"
#include "compat/linux/device.h"

#define PCI_ANY_ID 0xffffffffu
#define PCI_CLASS_STORAGE 0x01u
#define PCI_CLASS_NETWORK 0x02u
#define PCI_CLASS_DISPLAY 0x03u
#define PCI_CLASS_SERIAL 0x07u

struct pci_device_id {
    uint32_t vendor, device, subvendor, subdevice;
    uint32_t class, class_mask;
    uintptr_t driver_data;
};

#define PCI_DEVICE(vendor_id, device_id) \
    .vendor = (vendor_id), .device = (device_id), \
    .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID
#define PCI_DEVICE_CLASS(class_value, class_mask_value) \
    .vendor = PCI_ANY_ID, .device = PCI_ANY_ID, \
    .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID, \
    .class = (class_value), .class_mask = (class_mask_value)

struct pci_dev {
    struct device dev;
    dnl_pci_device_t *dnx;
    uint16_t vendor;
    uint16_t device;
    uint16_t subsystem_vendor;
    uint16_t subsystem_device;
    uint8_t revision;
    uint8_t irq;
    uint8_t devfn;
    uint8_t bus_number;
    uint32_t class;
    uint64_t dma_mask_value;
};

struct pci_driver {
    const char *name;
    const struct pci_device_id *id_table;
    int (*probe)(struct pci_dev *device, const struct pci_device_id *id);
    void (*remove)(struct pci_dev *device);
    dnl_pci_driver_t dnx_driver;
    dnl_pci_device_id_t dnx_ids[128];
    uint32_t dnx_id_count;
    uint8_t registered;
};

int pci_register_driver(struct pci_driver *driver);
void pci_unregister_driver(struct pci_driver *driver);
int pci_enable_device(struct pci_dev *device);
void pci_set_master(struct pci_dev *device);
void *pci_iomap(struct pci_dev *device, int bar, unsigned long max_length);
void pci_iounmap(struct pci_dev *device, void *address);
uint64_t pci_resource_start(const struct pci_dev *device, int bar);
uint64_t pci_resource_len(const struct pci_dev *device, int bar);
int pci_read_config_byte(const struct pci_dev *device, int offset,
                         uint8_t *value);
int pci_read_config_word(const struct pci_dev *device, int offset,
                         uint16_t *value);
int pci_read_config_dword(const struct pci_dev *device, int offset,
                          uint32_t *value);
int pci_write_config_word(const struct pci_dev *device, int offset,
                          uint16_t value);
int pci_write_config_dword(const struct pci_dev *device, int offset,
                           uint32_t value);
static inline void *pci_get_drvdata(const struct pci_dev *device) {
    return device ? device->dev.driver_data : 0;
}
static inline void pci_set_drvdata(struct pci_dev *device, void *data) {
    if (device) device->dev.driver_data = data;
}

#endif
