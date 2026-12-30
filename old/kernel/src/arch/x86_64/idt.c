#include "arch/x86_64/interrupts.h"

struct __attribute__((packed)) idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t attributes;
    uint16_t offset_middle;
    uint32_t offset_high;
    uint32_t reserved;
};

struct __attribute__((packed)) idt_pointer {
    uint16_t limit;
    uint64_t base;
};

extern void *isr_stub_table[48];
extern void isr_default(void);
extern void isr_spurious(void);
extern void isr_reschedule(void);
extern void isr_tlb_shootdown(void);

static struct idt_entry idt[256];

static void idt_set_gate(uint8_t vector, uintptr_t handler, uint8_t ist) {
    idt[vector].offset_low = (uint16_t)(handler & 0xffffu);
    idt[vector].selector = 0x08;
    idt[vector].ist = (uint8_t)(ist & 0x07u);
    idt[vector].attributes = 0x8e;
    idt[vector].offset_middle = (uint16_t)((handler >> 16) & 0xffffu);
    idt[vector].offset_high = (uint32_t)(handler >> 32);
    idt[vector].reserved = 0;
}

void interrupts_init(void) {
    for (uint32_t i = 0; i < 256; ++i)
        idt_set_gate((uint8_t)i, (uintptr_t)isr_default, 0);

    for (uint8_t i = 0; i < 48; ++i) {
        uint8_t ist = 0;
        if (i == 2u) ist = 2u;       /* NMI */
        else if (i == 8u) ist = 1u;  /* Double fault */
        else if (i == 18u) ist = 3u; /* Machine check */
        idt_set_gate(i, (uintptr_t)isr_stub_table[i], ist);
    }

    /* The APIC spurious vector must return without sending an EOI. */
    idt_set_gate(0xf0u, (uintptr_t)isr_tlb_shootdown, 0);
    idt_set_gate(0xf1u, (uintptr_t)isr_reschedule, 0);
    idt_set_gate(0xffu, (uintptr_t)isr_spurious, 0);

    interrupts_load();
}

void interrupts_load(void) {
    const struct idt_pointer pointer = {
        .limit = (uint16_t)(sizeof(idt) - 1u),
        .base = (uint64_t)(uintptr_t)idt
    };
    __asm__ volatile("lidt %0" : : "m"(pointer) : "memory");
}
