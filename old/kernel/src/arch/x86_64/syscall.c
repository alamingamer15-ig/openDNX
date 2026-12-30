#include "arch/x86_64/syscall.h"

#include "cpu/local.h"

#define IA32_EFER          0xc0000080u
#define IA32_STAR          0xc0000081u
#define IA32_LSTAR         0xc0000082u
#define IA32_FMASK         0xc0000084u
#define IA32_GS_BASE       0xc0000101u
#define IA32_KERNEL_GS_BASE 0xc0000102u
#define EFER_SCE           (1ull << 0)

extern void dnl_x86_64_syscall_entry(void);

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static inline void wrmsr(uint32_t msr, uint64_t value) {
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)value),
                     "d"((uint32_t)(value >> 32)) : "memory");
}

int syscall_init_cpu(uint32_t logical_id) {
    dnl_cpu_local_t *local = cpu_local_get(logical_id);
    if (!local || !local->kernel_stack_top)
        return -1;

    wrmsr(IA32_EFER, rdmsr(IA32_EFER) | EFER_SCE);
    /* SYSRET returns to CS=0x23 / SS=0x1b; SYSCALL enters CS=0x08 / SS=0x10. */
    wrmsr(IA32_STAR, (0x13ull << 48) | (0x08ull << 32));
    wrmsr(IA32_LSTAR, (uint64_t)(uintptr_t)dnl_x86_64_syscall_entry);
    /* Mask TF, IF and DF while executing the kernel entry path. */
    wrmsr(IA32_FMASK, (1ull << 8) | (1ull << 9) | (1ull << 10));
    wrmsr(IA32_GS_BASE, 0);
    wrmsr(IA32_KERNEL_GS_BASE, (uint64_t)(uintptr_t)local);
    return 0;
}

