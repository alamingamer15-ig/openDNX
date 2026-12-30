#include "arch/x86_64/pit.h"
#include "arch/x86_64/interrupts.h"
#include "arch/x86_64/pic.h"
#include "time/timer.h"

#define PIT_CHANNEL0 0x40u
#define PIT_COMMAND  0x43u
#define PIT_INPUT_HZ 1193182u

static volatile uint64_t ticks;

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static void pit_irq_handler(void) {
    ++ticks;
    dnl_timer_tick(ticks);
}

void pit_init(void) {
    uint32_t divisor = PIT_INPUT_HZ / PIT_FREQUENCY;
    if (divisor == 0u || divisor > 0xffffu)
        divisor = 0xffffu;

    ticks = 0;
    irq_register_handler(0, pit_irq_handler);

    /* Channel 0, lobyte/hibyte, square-wave generator, binary mode. */
    outb(PIT_COMMAND, 0x36u);
    outb(PIT_CHANNEL0, (uint8_t)(divisor & 0xffu));
    outb(PIT_CHANNEL0, (uint8_t)((divisor >> 8) & 0xffu));

    pic_unmask_irq(0);
}

uint64_t pit_get_ticks(void) {
    return ticks;
}
