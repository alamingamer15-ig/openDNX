#include "compat/linux/pci.h"

#define LINUX_PCI_MAX_DEVICES DNL_PCI_MAX_DEVICES
#define LINUX_PCI_MAX_DRIVERS 16u

static struct pci_dev pci_devices[LINUX_PCI_MAX_DEVICES];
static struct pci_driver *pci_drivers[LINUX_PCI_MAX_DRIVERS];

static struct pci_dev *pci_wrap(dnl_pci_device_t *device) {
    if (!device) return 0;
    for (uint32_t i = 0; i < LINUX_PCI_MAX_DEVICES; ++i) {
        struct pci_dev *wrapped = &pci_devices[i];
        if (wrapped->dnx == device) return wrapped;
        if (!wrapped->dnx) {
            wrapped->dnx = device;
            wrapped->vendor = device->vendor_id;
            wrapped->device = device->device_id;
            wrapped->revision = device->revision_id;
            wrapped->irq = device->interrupt_line;
            wrapped->devfn = (uint8_t)((device->device << 3) |
                                       device->function);
            wrapped->bus_number = device->bus;
            wrapped->dma_mask_value = 0xffffffffull;
            wrapped->dev.dma_mask = &wrapped->dma_mask_value;
            wrapped->dev.coherent_dma_mask = 0xffffffffull;
            wrapped->class = ((uint32_t)device->class_code << 16) |
                             ((uint32_t)device->subclass << 8) |
                             device->programming_interface;
            uint32_t subsystem = 0;
            if ((device->header_type & 0x7fu) == 0u &&
                dnl_pci_config_read32(device->bus, device->device,
                    device->function, 0x2cu, &subsystem) == 0) {
                wrapped->subsystem_vendor = (uint16_t)subsystem;
                wrapped->subsystem_device = (uint16_t)(subsystem >> 16);
            }
            return wrapped;
        }
    }
    return 0;
}

static int pci_linux_id_matches(const struct pci_device_id *id,
                                const struct pci_dev *device) {
    if (!id || !device) return 0;
    if (id->vendor != PCI_ANY_ID && id->vendor != device->vendor) return 0;
    if (id->device != PCI_ANY_ID && id->device != device->device) return 0;
    if (id->subvendor != PCI_ANY_ID &&
        id->subvendor != device->subsystem_vendor) return 0;
    if (id->subdevice != PCI_ANY_ID &&
        id->subdevice != device->subsystem_device) return 0;
    if (((device->class ^ id->class) & id->class_mask) != 0u) return 0;
    return 1;
}

static const struct pci_device_id *pci_find_id(
    const struct pci_driver *driver, const struct pci_dev *device) {
    if (!driver || !driver->id_table) return 0;
    for (uint32_t i = 0; i < driver->dnx_id_count; ++i)
        if (pci_linux_id_matches(&driver->id_table[i], device))
            return &driver->id_table[i];
    return 0;
}

static int pci_probe_adapter_for(uint32_t slot,
                                 dnl_pci_device_t *device) {
    if (slot >= LINUX_PCI_MAX_DRIVERS) return -1;
    struct pci_driver *driver = pci_drivers[slot];
    if (!driver || !driver->registered) return -1;
    struct pci_dev *wrapped = pci_wrap(device);
    if (!wrapped) return -1;
    const struct pci_device_id *id = pci_find_id(driver, wrapped);
    return id && driver->probe ? driver->probe(wrapped, id) : -1;
}

static void pci_remove_adapter_for(uint32_t slot,
                                   dnl_pci_device_t *device) {
    if (slot >= LINUX_PCI_MAX_DRIVERS) return;
    struct pci_driver *driver = pci_drivers[slot];
    if (!driver || !driver->registered ||
        device->driver != &driver->dnx_driver)
        return;
    struct pci_dev *wrapped = pci_wrap(device);
    if (wrapped && driver->remove) driver->remove(wrapped);
    if (wrapped) wrapped->dev.driver_data = 0;
}

#define DECLARE_PCI_ADAPTER(index) \
    static int pci_probe_##index(dnl_pci_device_t *device) { \
        return pci_probe_adapter_for(index, device); \
    } \
    static void pci_remove_##index(dnl_pci_device_t *device) { \
        pci_remove_adapter_for(index, device); \
    }
DECLARE_PCI_ADAPTER(0)
DECLARE_PCI_ADAPTER(1)
DECLARE_PCI_ADAPTER(2)
DECLARE_PCI_ADAPTER(3)
DECLARE_PCI_ADAPTER(4)
DECLARE_PCI_ADAPTER(5)
DECLARE_PCI_ADAPTER(6)
DECLARE_PCI_ADAPTER(7)
DECLARE_PCI_ADAPTER(8)
DECLARE_PCI_ADAPTER(9)
DECLARE_PCI_ADAPTER(10)
DECLARE_PCI_ADAPTER(11)
DECLARE_PCI_ADAPTER(12)
DECLARE_PCI_ADAPTER(13)
DECLARE_PCI_ADAPTER(14)
DECLARE_PCI_ADAPTER(15)
#undef DECLARE_PCI_ADAPTER

static int (*const pci_probe_adapters[LINUX_PCI_MAX_DRIVERS])(
    dnl_pci_device_t *) = {
    pci_probe_0, pci_probe_1, pci_probe_2, pci_probe_3,
    pci_probe_4, pci_probe_5, pci_probe_6, pci_probe_7,
    pci_probe_8, pci_probe_9, pci_probe_10, pci_probe_11,
    pci_probe_12, pci_probe_13, pci_probe_14, pci_probe_15
};
static void (*const pci_remove_adapters[LINUX_PCI_MAX_DRIVERS])(
    dnl_pci_device_t *) = {
    pci_remove_0, pci_remove_1, pci_remove_2, pci_remove_3,
    pci_remove_4, pci_remove_5, pci_remove_6, pci_remove_7,
    pci_remove_8, pci_remove_9, pci_remove_10, pci_remove_11,
    pci_remove_12, pci_remove_13, pci_remove_14, pci_remove_15
};

int pci_register_driver(struct pci_driver *driver) {
    if (!driver || !driver->name || !driver->name[0] ||
        !driver->id_table || !driver->probe || driver->registered)
        return -1;
    uint32_t count = 0;
    while (count < 128u) {
        const struct pci_device_id *id = &driver->id_table[count];
        if (!id->vendor && !id->device && !id->subvendor &&
            !id->subdevice && !id->class && !id->class_mask &&
            !id->driver_data)
            break;
        if ((id->vendor != PCI_ANY_ID && id->vendor > 0xffffu) ||
            (id->device != PCI_ANY_ID && id->device > 0xffffu) ||
            (id->subvendor != PCI_ANY_ID && id->subvendor > 0xffffu) ||
            (id->subdevice != PCI_ANY_ID && id->subdevice > 0xffffu))
            return -1;
        driver->dnx_ids[count].vendor = id->vendor == PCI_ANY_ID
            ? DNL_PCI_ANY_ID : (uint16_t)id->vendor;
        driver->dnx_ids[count].device = id->device == PCI_ANY_ID
            ? DNL_PCI_ANY_ID : (uint16_t)id->device;
        driver->dnx_ids[count].class_code = id->class;
        driver->dnx_ids[count].class_mask = id->class_mask;
        ++count;
    }
    if (!count || count == 128u) return -1;

    uint32_t slot = LINUX_PCI_MAX_DRIVERS;
    for (uint32_t i = 0; i < LINUX_PCI_MAX_DRIVERS; ++i) {
        if (pci_drivers[i] == driver) return -1;
        if (!pci_drivers[i] && slot == LINUX_PCI_MAX_DRIVERS) slot = i;
    }
    if (slot == LINUX_PCI_MAX_DRIVERS) return -1;

    driver->dnx_id_count = count;
    driver->dnx_driver.name = driver->name;
    driver->dnx_driver.id_table = driver->dnx_ids;
    driver->dnx_driver.id_count = count;
    driver->dnx_driver.probe = pci_probe_adapters[slot];
    driver->dnx_driver.remove = pci_remove_adapters[slot];
    pci_drivers[slot] = driver;
    driver->registered = 1u;
    if (dnl_pci_register_driver(&driver->dnx_driver) != 0) {
        driver->registered = 0u;
        pci_drivers[slot] = 0;
        return -1;
    }
    return 0;
}

void pci_unregister_driver(struct pci_driver *driver) {
    if (!driver || !driver->registered) return;
    if (dnl_pci_unregister_driver(&driver->dnx_driver) != 0) return;
    for (uint32_t i = 0; i < LINUX_PCI_MAX_DRIVERS; ++i)
        if (pci_drivers[i] == driver) pci_drivers[i] = 0;
    driver->registered = 0u;
    driver->dnx_id_count = 0u;
}

int pci_enable_device(struct pci_dev *device) {
    return device ? dnl_pci_enable_device(device->dnx) : -1;
}
void pci_set_master(struct pci_dev *device) {
    if (device) (void)dnl_pci_set_master(device->dnx);
}
void *pci_iomap(struct pci_dev *device, int bar, unsigned long max_length) {
    if (!device || bar < 0 || bar >= (int)DNL_PCI_BAR_COUNT) return 0;
    return dnl_pci_iomap(device->dnx, (uint32_t)bar, max_length);
}
void pci_iounmap(struct pci_dev *device, void *address) {
    (void)device;
    (void)dnl_pci_iounmap(address);
}
uint64_t pci_resource_start(const struct pci_dev *device, int bar) {
    if (!device || !device->dnx || bar < 0 ||
        bar >= (int)DNL_PCI_BAR_COUNT) return 0;
    dnl_pci_bar_t decoded;
    return dnl_pci_bar_decode(device->dnx, (uint32_t)bar, &decoded) == 0 &&
           decoded.valid ? decoded.base : 0;
}
uint64_t pci_resource_len(const struct pci_dev *device, int bar) {
    if (!device || !device->dnx || bar < 0 ||
        bar >= (int)DNL_PCI_BAR_COUNT) return 0;
    uint64_t size = 0;
    return dnl_pci_bar_size(device->dnx, (uint32_t)bar, &size) == 0
        ? size : 0;
}
int pci_read_config_byte(const struct pci_dev *device, int offset,
                         uint8_t *value) {
    return (!device || !device->dnx || offset < 0 || offset > 255)
        ? -1 : dnl_pci_config_read8(device->dnx->bus, device->dnx->device,
                                    device->dnx->function, (uint8_t)offset,
                                    value);
}
int pci_read_config_word(const struct pci_dev *device, int offset,
                         uint16_t *value) {
    return (!device || !device->dnx || offset < 0 || offset > 254)
        ? -1 : dnl_pci_config_read16(device->dnx->bus, device->dnx->device,
                                     device->dnx->function, (uint8_t)offset,
                                     value);
}
int pci_read_config_dword(const struct pci_dev *device, int offset,
                          uint32_t *value) {
    return (!device || !device->dnx || offset < 0 || offset > 252)
        ? -1 : dnl_pci_config_read32(device->dnx->bus, device->dnx->device,
                                     device->dnx->function, (uint8_t)offset,
                                     value);
}
int pci_write_config_word(const struct pci_dev *device, int offset,
                          uint16_t value) {
    return (!device || !device->dnx || offset < 0 || offset > 254)
        ? -1 : dnl_pci_config_write16(device->dnx->bus, device->dnx->device,
                                      device->dnx->function, (uint8_t)offset,
                                      value);
}
int pci_write_config_dword(const struct pci_dev *device, int offset,
                           uint32_t value) {
    return (!device || !device->dnx || offset < 0 || offset > 252)
        ? -1 : dnl_pci_config_write32(device->dnx->bus, device->dnx->device,
                                      device->dnx->function, (uint8_t)offset,
                                      value);
}
