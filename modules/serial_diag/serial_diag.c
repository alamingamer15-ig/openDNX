#include <linux/completion.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/printk.h>
#include "device/device.h"

MODULE_INFO(name, "serial_diag");
MODULE_LICENSE("GPL");
MODULE_AUTHOR("openDNX");
MODULE_DESCRIPTION("x86 16550 UART diagnostic probe driver");
MODULE_VERSION("1.0.0");
MODULE_VERMAGIC();

#define UART_COM1_DEFAULT 0x3f8u
#define UART_REG_LSR      5u
#define UART_REG_SCR      7u

static uint32_t base_port = UART_COM1_DEFAULT;
module_param(base_port, uint, 0644);
MODULE_PARM_DESC(base_port, "x86 I/O port base of 16550 UART (default 0x3f8)");

static dnl_device_t diag_dev;
static struct completion probe_done;
static uint8_t diag_registered = 0;
static uint8_t uart_present = 0;

static int probe_uart_scratch(uint16_t port) {
    uint8_t saved = inb((unsigned long)(port + UART_REG_SCR));
    outb(0x5au, (unsigned long)(port + UART_REG_SCR));
    uint8_t r1 = inb((unsigned long)(port + UART_REG_SCR));
    outb(0xa5u, (unsigned long)(port + UART_REG_SCR));
    uint8_t r2 = inb((unsigned long)(port + UART_REG_SCR));
    outb(saved, (unsigned long)(port + UART_REG_SCR));
    return (r1 == 0x5au && r2 == 0xa5u);
}

static int64_t diag_read(dnl_device_t *dev, uint64_t offset,
                         void *buffer, uint64_t length) {
    uint8_t lsr;
    (void)dev;
    if (offset != 0u || !buffer || length < 2u)
        return -22;
    lsr = inb((unsigned long)(base_port + UART_REG_LSR));
    ((uint8_t *)buffer)[0] = uart_present;
    ((uint8_t *)buffer)[1] = lsr;
    return 2;
}

static const dnl_device_ops_t diag_ops = {
    .read = diag_read
};

static int __init serial_diag_init(void) {
    uint16_t port = (uint16_t)(base_port & 0xffffu);
    int rc;

    init_completion(&probe_done);
    uart_present = (uint8_t)probe_uart_scratch(port);
    complete(&probe_done);

    rc = dnl_device_init(&diag_dev, "ttyS0_diag", DNL_DEVICE_CLASS_CHARACTER,
                         &diag_ops, 0);
    if (rc != 0)
        return rc;
    rc = dnl_device_register(&diag_dev);
    if (rc != 0)
        return rc;
    diag_registered = 1;

    pr_info("serial_diag: port=0x%x scratch_ok=%u\n",
            (unsigned)port, (unsigned)uart_present);
    return 0;
}

static void __exit serial_diag_exit(void) {
    if (diag_registered) {
        (void)dnl_device_unregister(&diag_dev);
        diag_registered = 0;
    }
    pr_info("serial_diag: unloaded\n");
}

module_init(serial_diag_init);
module_exit(serial_diag_exit);
