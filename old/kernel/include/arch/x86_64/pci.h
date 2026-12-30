#ifndef DNL_X86_64_PCI_H
#define DNL_X86_64_PCI_H

#include <stdint.h>

#define DNL_PCI_MAX_DEVICES 256u
#define DNL_PCI_BAR_COUNT 6u

#define DNL_PCI_ANY_ID 0xffffu

typedef struct dnl_pci_device dnl_pci_device_t;
typedef struct dnl_pci_driver dnl_pci_driver_t;

typedef struct {
    uint16_t vendor;
    uint16_t device;
    uint32_t class_code;
    uint32_t class_mask;
} dnl_pci_device_id_t;

typedef enum {
    DNL_PCI_BAR_NONE = 0,
    DNL_PCI_BAR_IO,
    DNL_PCI_BAR_MEMORY32,
    DNL_PCI_BAR_MEMORY64
} dnl_pci_bar_type_t;

typedef struct {
    dnl_pci_bar_type_t type;
    uint64_t base;
    uint8_t prefetchable;
    uint8_t valid;
} dnl_pci_bar_t;

struct dnl_pci_device {
    uint8_t bus;
    uint8_t device;
    uint8_t function;
    uint8_t header_type;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t revision_id;
    uint8_t programming_interface;
    uint8_t subclass;
    uint8_t class_code;
    uint8_t interrupt_line;
    uint8_t interrupt_pin;
    uint32_t bars[DNL_PCI_BAR_COUNT];
    dnl_pci_driver_t *driver;
    void *driver_data;
    uint8_t binding;
};

struct dnl_pci_driver {
    const char *name;
    const dnl_pci_device_id_t *id_table;
    uint32_t id_count;
    int (*probe)(dnl_pci_device_t *device);
    void (*remove)(dnl_pci_device_t *device);
};

/* Legacy PCI configuration mechanism #1 (CF8/CFC), x86_64 only. */
int dnl_pci_config_read8(uint8_t bus, uint8_t device, uint8_t function,
                         uint8_t offset, uint8_t *value);
int dnl_pci_config_read16(uint8_t bus, uint8_t device, uint8_t function,
                          uint8_t offset, uint16_t *value);
int dnl_pci_config_read32(uint8_t bus, uint8_t device, uint8_t function,
                          uint8_t offset, uint32_t *value);
int dnl_pci_config_write16(uint8_t bus, uint8_t device, uint8_t function,
                           uint8_t offset, uint16_t value);
int dnl_pci_config_write32(uint8_t bus, uint8_t device, uint8_t function,
                           uint8_t offset, uint32_t value);

/* Scans all buses without changing BARs, command bits, or bridge routing. */
int dnl_pci_init(void);
uint32_t dnl_pci_device_count(void);
int dnl_pci_device_get(uint32_t index, dnl_pci_device_t *out);

/* Decode an already assigned BAR. This never probes or modifies hardware. */
int dnl_pci_bar_decode(const dnl_pci_device_t *device, uint32_t index,
                      dnl_pci_bar_t *out);
/* Temporarily disables decode, probes the selected BAR mask, then restores it. */
int dnl_pci_bar_size(const dnl_pci_device_t *device, uint32_t index,
                     uint64_t *size);
/* Enable assigned I/O or memory decoding; bus mastering is explicit. */
int dnl_pci_enable_device(dnl_pci_device_t *device);
int dnl_pci_set_master(dnl_pci_device_t *device);
/* Map an assigned memory BAR. max_length==0 maps the complete BAR. */
void *dnl_pci_iomap(dnl_pci_device_t *device, uint32_t bar,
                    uint64_t max_length);
int dnl_pci_iounmap(void *mapping);

/* Fixed-capacity PCI driver core. Probe/remove callbacks run without locks. */
int dnl_pci_register_driver(dnl_pci_driver_t *driver);
int dnl_pci_unregister_driver(dnl_pci_driver_t *driver);
int dnl_pci_bind_all(void);

#endif
