#include "arch/x86_64/gdt.h"
#include "cpu/local.h"
#include "arch/x86_64/syscall.h"

#include <stddef.h>

#define GDT_CPU_COUNT DNL_MAX_CPUS

typedef struct __attribute__((packed)) {
    uint32_t reserved0;
    uint64_t rsp0, rsp1, rsp2, reserved1;
    uint64_t ist1, ist2, ist3, ist4, ist5, ist6, ist7;
    uint64_t reserved2;
    uint16_t reserved3, iomap_base;
} x86_64_tss_t;

typedef struct __attribute__((packed)) {
    uint16_t limit;
    uint64_t base;
} x86_64_gdt_pointer_t;

typedef struct {
    uint64_t entries[7] __attribute__((aligned(16)));
    x86_64_tss_t tss __attribute__((aligned(16)));
    uint8_t double_fault_stack[4096] __attribute__((aligned(16)));
    uint8_t nmi_stack[4096] __attribute__((aligned(16)));
    uint8_t machine_check_stack[4096] __attribute__((aligned(16)));
    uint8_t ready;
} x86_64_cpu_gdt_t;

static x86_64_cpu_gdt_t cpu_gdts[GDT_CPU_COUNT];
extern uint8_t boot_stack_top[];
extern void dnl_x86_64_load_gdt(const x86_64_gdt_pointer_t *pointer);

static void set_tss_descriptor(uint64_t *gdt, uint64_t base,
                               uint32_t limit) {
    gdt[5] = ((uint64_t)(limit & 0xffffu)) |
             ((base & 0xffffffull) << 16) |
             (0x89ull << 40) |
             ((uint64_t)((limit >> 16) & 0x0fu) << 48) |
             (((base >> 24) & 0xffull) << 56);
    gdt[6] = base >> 32;
}

int gdt_init_cpu(uint32_t logical_id, uint64_t kernel_stack_top) {
    if (logical_id >= GDT_CPU_COUNT || !kernel_stack_top ||
        (kernel_stack_top & 0x0full))
        return -1;

    x86_64_cpu_gdt_t *cpu = &cpu_gdts[logical_id];
    for (unsigned i = 0; i < 7; ++i)
        cpu->entries[i] = 0;

    cpu->entries[1] = 0x00af9a000000ffffull;
    cpu->entries[2] = 0x00cf92000000ffffull;
    cpu->entries[3] = 0x00cff2000000ffffull;
    cpu->entries[4] = 0x00affa000000ffffull;

    cpu->tss.rsp0 = kernel_stack_top;
    cpu->tss.ist1 = (uint64_t)(uintptr_t)
        (cpu->double_fault_stack + sizeof(cpu->double_fault_stack));
    cpu->tss.ist2 = (uint64_t)(uintptr_t)
        (cpu->nmi_stack + sizeof(cpu->nmi_stack));
    cpu->tss.ist3 = (uint64_t)(uintptr_t)
        (cpu->machine_check_stack + sizeof(cpu->machine_check_stack));
    cpu->tss.iomap_base = (uint16_t)sizeof(cpu->tss);
    set_tss_descriptor(cpu->entries, (uint64_t)(uintptr_t)&cpu->tss,
                       (uint32_t)sizeof(cpu->tss) - 1u);

    const x86_64_gdt_pointer_t pointer = {
        .limit = (uint16_t)(sizeof(cpu->entries) - 1u),
        .base = (uint64_t)(uintptr_t)cpu->entries
    };
    dnl_x86_64_load_gdt(&pointer);
    cpu->ready = 1;
    dnl_cpu_local_t *local = cpu_local_get(logical_id);
    if (local)
        local->kernel_stack_top = kernel_stack_top;
    if (syscall_init_cpu(logical_id) != 0)
        return -1;
    return 0;
}

void gdt_init(void) {
    (void)gdt_init_cpu(0, (uint64_t)(uintptr_t)boot_stack_top);
}

void gdt_set_kernel_stack(uint64_t stack_top) {
    if (!stack_top)
        return;
    const uint32_t id = cpu_local_current_id();
    if (id < GDT_CPU_COUNT && cpu_gdts[id].ready) {
        cpu_gdts[id].tss.rsp0 = stack_top;
        dnl_cpu_local_t *local = cpu_local_get(id);
        if (local)
            __atomic_store_n(&local->kernel_stack_top, stack_top, __ATOMIC_RELEASE);
    }
}
