#include "arch/cpu.h"

/* i686 backend: EFLAGS.IF is the interrupt-enable state. */
dnl_irq_state_t dnl_cpu_irq_save(void) {
    uint32_t flags;
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
    return (dnl_irq_state_t)flags;
}

void dnl_cpu_irq_restore(dnl_irq_state_t state) {
    uint32_t flags = (uint32_t)state;
    __asm__ volatile("pushl %0; popfl" : : "r"(flags) : "memory", "cc");
}

void dnl_cpu_relax(void) {
    __asm__ volatile("pause" ::: "memory");
}

_Noreturn void dnl_cpu_halt(void) {
    __asm__ volatile("cli" ::: "memory");
    for (;;) __asm__ volatile("hlt" ::: "memory");
}

void dnl_cpu_memory_barrier(void) {
    __asm__ volatile("" ::: "memory");
}
