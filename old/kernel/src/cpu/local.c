#include "cpu/local.h"

static dnl_cpu_local_t cpu_locals[DNL_MAX_CPUS];
static volatile uint32_t registry_lock;
static volatile uint64_t online_mask;

static uint32_t read_apic_id(void) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid"
        : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
        : "a"(1u), "c"(0u));
    return (b >> 24) & 0xffu;
}

static void lock_registry(void) {
    while (__atomic_test_and_set(&registry_lock, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
}
static void unlock_registry(void) {
    __atomic_clear(&registry_lock, __ATOMIC_RELEASE);
}

int cpu_local_init_bsp(void) {
    for (uint32_t i = 0; i < DNL_MAX_CPUS; ++i) {
        cpu_locals[i].logical_id = i;
        cpu_locals[i].apic_id = 0xffffffffu;
        cpu_locals[i].online = 0;
        cpu_locals[i].kernel_stack_top = 0;
        cpu_locals[i].current_task = 0;
        cpu_locals[i].reschedule_pending = 0;
        cpu_locals[i].ticks = 0;
    }
    const uint32_t apic_id = read_apic_id();
    cpu_locals[0].apic_id = apic_id;
    cpu_locals[0].online = 1;
    __atomic_store_n(&online_mask, 1ull, __ATOMIC_RELEASE);
    return 0;
}

int cpu_local_register_ap(uint32_t apic_id, uint64_t stack_top,
                          uint32_t *logical_id) {
    if (!stack_top || !logical_id || apic_id == 0xffffffffu)
        return -1;
    lock_registry();
    for (uint32_t i = 0; i < DNL_MAX_CPUS; ++i) {
        if (cpu_locals[i].apic_id == apic_id) {
            *logical_id = i;
            unlock_registry();
            return -1;
        }
    }
    for (uint32_t i = 1; i < DNL_MAX_CPUS; ++i) {
        if (cpu_locals[i].apic_id == 0xffffffffu) {
            cpu_locals[i].apic_id = apic_id;
            cpu_locals[i].kernel_stack_top = stack_top;
            *logical_id = i;
            unlock_registry();
            return 0;
        }
    }
    unlock_registry();
    return -1;
}

int cpu_local_mark_online(uint32_t logical_id) {
    if (logical_id >= DNL_MAX_CPUS ||
        cpu_locals[logical_id].apic_id == 0xffffffffu)
        return -1;
    __atomic_store_n(&cpu_locals[logical_id].online, 1u, __ATOMIC_RELEASE);
    __atomic_fetch_or(&online_mask, 1ull << logical_id, __ATOMIC_ACQ_REL);
    return 0;
}

uint32_t cpu_local_current_apic_id(void) {
    return read_apic_id();
}
uint32_t cpu_local_current_id(void) {
    const uint32_t apic_id = read_apic_id();
    for (uint32_t i = 0; i < DNL_MAX_CPUS; ++i)
        if (cpu_locals[i].apic_id == apic_id)
            return i;
    return 0;
}
dnl_cpu_local_t *cpu_local_get(uint32_t logical_id) {
    return logical_id < DNL_MAX_CPUS ? &cpu_locals[logical_id] : 0;
}
uint32_t cpu_local_online_count(void) {
    uint64_t mask = __atomic_load_n(&online_mask, __ATOMIC_ACQUIRE);
    uint32_t count = 0;
    while (mask) { count += (uint32_t)(mask & 1u); mask >>= 1; }
    return count;
}
uint64_t cpu_local_online_mask(void) {
    return __atomic_load_n(&online_mask, __ATOMIC_ACQUIRE);
}
