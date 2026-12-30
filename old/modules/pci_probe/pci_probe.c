#include <linux/gfp.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/printk.h>
#include <linux/slab.h>

MODULE_INFO(name, "pci_probe");
MODULE_LICENSE("GPL");
MODULE_AUTHOR("openDNX");
MODULE_DESCRIPTION("Linux-compatible PCI class enumeration driver");
MODULE_VERSION("1.0.0");
MODULE_VERMAGIC();

static bool verbose = true;
module_param(verbose, bool, 0644);
MODULE_PARM_DESC(verbose, "Log BAR addresses and lengths on probe");

struct pci_probe_state {
    uint16_t vendor;
    uint16_t device;
    uint64_t bar0_start;
    uint64_t bar0_len;
};

static const struct pci_device_id pci_probe_ids[] = {
    { PCI_DEVICE_CLASS(PCI_CLASS_STORAGE << 16, 0xff0000u) },
    { PCI_DEVICE_CLASS(PCI_CLASS_NETWORK << 16, 0xff0000u) },
    { PCI_DEVICE_CLASS(PCI_CLASS_DISPLAY << 16, 0xff0000u) },
    { 0 }
};

static int pci_probe_attach(struct pci_dev *pdev,
                            const struct pci_device_id *id) {
    struct pci_probe_state *st;
    (void)id;

    if (!pdev)
        return -22;

    st = (struct pci_probe_state *)kzalloc(sizeof(*st), GFP_KERNEL);
    if (!st)
        return -12; /* -ENOMEM */

    st->vendor = pdev->vendor;
    st->device = pdev->device;
    st->bar0_start = pci_resource_start(pdev, 0);
    st->bar0_len = pci_resource_len(pdev, 0);
    pci_set_drvdata(pdev, st);

    if (verbose) {
        pr_info("pci_probe: %u:%u vendor=0x%x device=0x%x bar0=0x%llx len=0x%llx\n",
                (unsigned)pdev->bus_number, (unsigned)pdev->devfn,
                (unsigned)st->vendor, (unsigned)st->device,
                (unsigned long long)st->bar0_start,
                (unsigned long long)st->bar0_len);
    }
    return 0;
}

static void pci_probe_detach(struct pci_dev *pdev) {
    struct pci_probe_state *st = (struct pci_probe_state *)pci_get_drvdata(pdev);
    if (st) {
        if (verbose) {
            pr_info("pci_probe: detached vendor=0x%x device=0x%x\n",
                    (unsigned)st->vendor, (unsigned)st->device);
        }
        (void)kfree(st);
        pci_set_drvdata(pdev, 0);
    }
}

static struct pci_driver pci_probe_driver = {
    .name = "pci_probe",
    .id_table = pci_probe_ids,
    .probe = pci_probe_attach,
    .remove = pci_probe_detach
};

static int __init pci_probe_init(void) {
    int rc = pci_register_driver(&pci_probe_driver);
    if (rc != 0) {
        pr_err("pci_probe: pci_register_driver failed (%d)\n", rc);
        return rc;
    }
    pr_info("pci_probe: registered\n");
    return 0;
}

static void __exit pci_probe_exit(void) {
    pci_unregister_driver(&pci_probe_driver);
    pr_info("pci_probe: unregistered\n");
}

module_init(pci_probe_init);
module_exit(pci_probe_exit);
