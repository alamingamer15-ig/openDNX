#include "modules/smp.h"
#include "arch/x86_64/acpi.h"
#include "arch/x86_64/apic.h"
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/interrupts.h"
#include "cpu/local.h"
#include "sched/task.h"
#include <stddef.h>

#define AP_TRAMPOLINE_ADDRESS 0x8000u
#define AP_PARAMETER_ADDRESS  0x9000u
#define AP_STARTUP_VECTOR     0x08u
#define AP_STACK_SIZE         16384u
#define AP_START_TIMEOUT      10000000u

typedef struct {
    uint32_t apic_id;
    uint32_t logical_id;
    uint64_t stack_top;
    uint64_t cr3;
    uint64_t entry;
} __attribute__((packed, aligned(8))) ap_parameter_t;

static uint8_t ap_stacks[DNL_MAX_CPUS - 1u][AP_STACK_SIZE] __attribute__((aligned(16)));
static uint32_t online_count = 1;
extern uint8_t ap_trampoline_start[], ap_trampoline_end[];
extern uint8_t boot_stack_top[];

static void copy_bytes(volatile uint8_t *dst, const uint8_t *src, size_t n) {
    for (size_t i = 0; i < n; ++i) dst[i] = src[i];
}
static void delay_startup(void) {
    for (volatile uint32_t i = 0; i < 1000000u; ++i)
        __asm__ volatile("pause");
}
static uint8_t serial_in(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
static void serial_out(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}
static void serial_text(const char *s) {
    while (*s) {
        while ((serial_in(0x3fdu) & 0x20u) == 0)
            __asm__ volatile("pause");
        serial_out(0x3f8u, (uint8_t)*s++);
    }
}
static void serial_number(uint32_t value) {
    char b[10]; uint32_t n = 0;
    if (!value) { serial_text("0"); return; }
    while (value) { b[n++] = (char)('0' + value % 10u); value /= 10u; }
    while (n) { char c[2] = { b[--n], 0 }; serial_text(c); }
}
int smp_init(const void *rsdp_override, uint32_t rsdp_length) {
    dnl_acpi_cpu_list_t cpus;
    if (!lapic_is_available() || acpi_discover_cpus(rsdp_override, rsdp_length, &cpus) != 0) {
        serial_text("SMP: ACPI MADT unavailable; remaining on BSP\n");
        return 0;
    }
    serial_text("SMP: MADT parsed; enabled CPUs=");
    serial_number(cpus.count);
    serial_text("\n");
    const uint32_t bsp_apic = cpu_local_current_apic_id();
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    const size_t trampoline_size = (size_t)(ap_trampoline_end - ap_trampoline_start);
    if (!trampoline_size || trampoline_size > 0x1000u) return -1;
    copy_bytes((volatile uint8_t *)(uintptr_t)AP_TRAMPOLINE_ADDRESS,
               ap_trampoline_start, trampoline_size);
    serial_text("SMP: AP trampoline copied to low memory\n");
    volatile ap_parameter_t *params =
        (volatile ap_parameter_t *)(uintptr_t)AP_PARAMETER_ADDRESS;
    for (uint32_t i = 0; i < DNL_MAX_CPUS; ++i)
        params[i].apic_id = 0xffffffffu;

    uint32_t launched = 0;
    uint32_t startup_failures = 0;
    for (uint32_t i = 0; i < cpus.count && launched < DNL_MAX_CPUS - 1u; ++i) {
        const uint32_t apic_id = cpus.apic_ids[i];
        if (apic_id == bsp_apic) continue;
        uint32_t logical_id = 0;
        uint8_t *stack = ap_stacks[launched];
        const uint64_t stack_top = (uint64_t)(uintptr_t)(stack + AP_STACK_SIZE);
        if (cpu_local_register_ap(apic_id, stack_top, &logical_id) != 0) {
            ++startup_failures;
            continue;
        }
        params[logical_id].apic_id = apic_id;
        params[logical_id].logical_id = logical_id;
        params[logical_id].stack_top = stack_top;
        params[logical_id].cr3 = cr3;
        params[logical_id].entry = (uint64_t)(uintptr_t)smp_ap_entry;
        ++launched;
    }

    serial_text("SMP: APs registered=");
    serial_number(launched);
    serial_text("; sending INIT/SIPI\n");
    for (uint32_t id = 1; id <= launched; ++id) {
        dnl_cpu_local_t *local = cpu_local_get(id);
        if (!local || local->apic_id == 0xffffffffu) continue;
        serial_text("SMP: INIT APIC ID ");
        serial_number(local->apic_id);
        serial_text("\n");
        if (lapic_send_init(local->apic_id) != 0) {
            serial_text("SMP: INIT delivery failed\n");
            ++startup_failures;
            continue;
        }
        delay_startup();
        if (lapic_send_startup(local->apic_id, AP_STARTUP_VECTOR) != 0) {
            serial_text("SMP: first SIPI delivery failed\n");
            ++startup_failures;
            continue;
        }
        delay_startup();
        (void)lapic_send_startup(local->apic_id, AP_STARTUP_VECTOR);
        serial_text("SMP: SIPI sequence sent\n");
    }

    for (uint32_t spin = 0; spin < AP_START_TIMEOUT; ++spin) {
        online_count = cpu_local_online_count();
        if (online_count >= launched + 1u) break;
        __asm__ volatile("pause");
    }
    serial_text("SMP: AP online wait finished\n");
    serial_text("SMP: discovered ");
    serial_number(cpus.count);
    serial_text(" enabled ACPI CPUs; online ");
    serial_number(online_count);
    serial_text("\n");
    if (startup_failures || online_count != launched + 1u) {
        serial_text("SMP: AP startup incomplete; refusing partial SMP state\n");
        return -1;
    }
    return 0;
}

void smp_ap_entry(uint32_t logical_id, uint64_t stack_top) {
    if (logical_id == 0 || logical_id >= DNL_MAX_CPUS || !stack_top)
        for (;;) __asm__ volatile("cli; hlt");
    if (gdt_init_cpu(logical_id, stack_top) != 0)
        for (;;) __asm__ volatile("cli; hlt");
    interrupts_load();
    if (!lapic_init())
        for (;;) __asm__ volatile("cli; hlt");
    if (cpu_local_mark_online(logical_id) != 0)
        for (;;) __asm__ volatile("cli; hlt");
    scheduler_ap_idle();
}

uint32_t smp_online_count(void) {
    return cpu_local_online_count();
}
