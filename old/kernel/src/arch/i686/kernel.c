#include <stdint.h>
#include "arch/cpu.h"
#define VGA_TEXT ((volatile uint16_t *)0xB8000)
#define COM1 0x3F8u
#define MULTIBOOT2_MAGIC 0x36D76289u
static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}
static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
static void serial_init(void) {
    outb(COM1 + 1, 0); outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 3); outb(COM1 + 1, 0);
    outb(COM1 + 3, 3); outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
}
static void serial_write(const char *s) {
    while (*s) {
        while (!(inb(COM1 + 5) & 0x20)) dnl_cpu_relax();
        if (*s == '\n') outb(COM1, '\r');
        outb(COM1, (uint8_t)*s++);
    }
}
static void vga_clear(void) {
    for (uint32_t i = 0; i < 80u * 25u; ++i)
        VGA_TEXT[i] = 0x0000u; /* black background, black foreground */
}
__attribute__((noreturn))
void i686_kernel_main(uint32_t magic, uint32_t multiboot_info) {
    (void)multiboot_info;
    serial_init();
    serial_write("[BOOT] i686 serial console online\n");
    serial_write("[BOOT] entered kernel through Multiboot2\n");
    if (magic != MULTIBOOT2_MAGIC) {
        serial_write("def-not-linux i686: invalid Multiboot2 magic\n");
        dnl_cpu_halt();
    }
    serial_write("[BOOT] Multiboot2 magic validated\n");
    vga_clear();
    serial_write("[CONSOLE] VGA text buffer cleared (black)\n");
    serial_write("def-not-linux\nArchitecture: i686 (32-bit)\n");
    serial_write("Bootloader: GRUB Multiboot2\n");
    serial_write("VGA text output: initialized\n");
    serial_write("Serial output: initialized\n");
    serial_write("[BOOT] minimal i686 platform initialization complete\n");
    serial_write("[INFO] memory management, interrupts and scheduler are not yet ported\n");
    serial_write("Status: READY\n");
    for (;;) __asm__ volatile("cli; hlt");
}
