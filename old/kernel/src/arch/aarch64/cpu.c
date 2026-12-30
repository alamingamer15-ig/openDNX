#include "arch/cpu.h"

/* AArch64 DAIF.I is bit 7; preserve the complete prior DAIF value. */
dnl_irq_state_t dnl_cpu_irq_save(void) {
    uint64_t daif;
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #2"
                     : "=r"(daif) : : "memory");
    return (dnl_irq_state_t)daif;
}

void dnl_cpu_irq_restore(dnl_irq_state_t state) {
    uint64_t daif = (uint64_t)state;
    __asm__ volatile("msr daif, %0" : : "r"(daif) : "memory");
}

void dnl_cpu_relax(void) {
    __asm__ volatile("yield" ::: "memory");
}

_Noreturn void dnl_cpu_halt(void) {
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    for (;;) __asm__ volatile("wfe" ::: "memory");
}

void dnl_cpu_memory_barrier(void) {
    __asm__ volatile("dmb ish" ::: "memory");
}
