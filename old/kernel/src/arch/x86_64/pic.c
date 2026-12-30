#include "arch/x86_64/pic.h"

#define PIC1_COMMAND 0x20u
#define PIC1_DATA    0x21u
#define PIC2_COMMAND 0xa0u
#define PIC2_DATA    0xa1u
#define PIC_EOI      0x20u
#define PIC_READ_ISR 0x0bu

static uint8_t master_mask = 0xffu;
static uint8_t slave_mask = 0xffu;

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void io_wait(void) {
    outb(0x80u, 0);
}

void pic_init(void) {
    /* Mask every line while the controllers are being reprogrammed. */
    outb(PIC1_DATA, 0xffu);
    outb(PIC2_DATA, 0xffu);

    outb(PIC1_COMMAND, 0x11u); io_wait();
    outb(PIC2_COMMAND, 0x11u); io_wait();
    outb(PIC1_DATA, 0x20u); io_wait();
    outb(PIC2_DATA, 0x28u); io_wait();
    outb(PIC1_DATA, 0x04u); io_wait();
    outb(PIC2_DATA, 0x02u); io_wait();
    outb(PIC1_DATA, 0x01u); io_wait();
    outb(PIC2_DATA, 0x01u); io_wait();

    master_mask = 0xffu;
    slave_mask = 0xffu;
    outb(PIC1_DATA, master_mask);
    outb(PIC2_DATA, slave_mask);
}

void pic_unmask_irq(uint8_t irq) {
    if (irq >= 16u) return;

    if (irq < 8u) {
        master_mask = (uint8_t)(master_mask & (uint8_t)~(1u << irq));
        /* The cascade line must be enabled when any slave IRQ is enabled. */
        if (slave_mask != 0xffu)
            master_mask = (uint8_t)(master_mask & (uint8_t)~(1u << 2));
        outb(PIC1_DATA, master_mask);
    } else {
        slave_mask = (uint8_t)(slave_mask & (uint8_t)~(1u << (irq - 8u)));
        master_mask = (uint8_t)(master_mask & (uint8_t)~(1u << 2));
        outb(PIC2_DATA, slave_mask);
        outb(PIC1_DATA, master_mask);
    }
}

void pic_mask_irq(uint8_t irq) {
    if (irq >= 16u) return;
    if (irq < 8u) {
        master_mask = (uint8_t)(master_mask | (uint8_t)(1u << irq));
        outb(PIC1_DATA, master_mask);
    } else {
        slave_mask = (uint8_t)(slave_mask | (uint8_t)(1u << (irq - 8u)));
        if (slave_mask == 0xffu)
            master_mask = (uint8_t)(master_mask | (uint8_t)(1u << 2));
        outb(PIC2_DATA, slave_mask);
        outb(PIC1_DATA, master_mask);
    }
}

int pic_is_spurious(uint8_t irq) {
    if (irq == 7u) {
        outb(PIC1_COMMAND, PIC_READ_ISR);
        return (inb(PIC1_COMMAND) & 0x80u) == 0;
    }
    if (irq == 15u) {
        outb(PIC2_COMMAND, PIC_READ_ISR);
        if ((inb(PIC2_COMMAND) & 0x80u) == 0) {
            /* A spurious slave interrupt still requires master cascade EOI. */
            outb(PIC1_COMMAND, PIC_EOI);
            return 1;
        }
    }
    return 0;
}

void pic_send_eoi(uint8_t irq) {
    if (irq >= 8u)
        outb(PIC2_COMMAND, PIC_EOI);
    outb(PIC1_COMMAND, PIC_EOI);
}
