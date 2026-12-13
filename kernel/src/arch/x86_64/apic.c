#include "arch/x86_64/apic.h"
#include "sync/spinlock.h"

#define IA32_APIC_BASE_MSR 0x1bu
#define APIC_BASE_ENABLE (1ull << 11)
#define APIC_BASE_X2APIC (1ull << 10)
#define APIC_SVR 0x0f0u
#define APIC_TPR 0x080u
#define APIC_EOI 0x0b0u
#define APIC_ID 0x020u
#define APIC_ICR_LOW 0x300u
#define APIC_ICR_HIGH 0x310u
#define APIC_ICR_DELIVERY_PENDING (1u << 12)
#define APIC_ICR_INIT (5u << 8)
#define APIC_ICR_STARTUP (6u << 8)
#define APIC_ICR_LEVEL_ASSERT (1u << 14)
#define APIC_ICR_TRIGGER_LEVEL (1u << 15)
#define APIC_LVT_TIMER 0x320u
#define APIC_LVT_THERMAL 0x330u
#define APIC_LVT_PERF 0x340u
#define APIC_LVT_ERROR 0x370u
#define APIC_LVT_MASKED (1u << 16)
#define APIC_SPURIOUS_VECTOR 0xffu
#define APIC_INIT_ASSERT_DELAY_LOOPS 1000000u

static volatile uint32_t *lapic;
static volatile uint32_t available;
static dnl_spinlock_t icr_lock = DNL_SPINLOCK_INITIALIZER;

static inline void cpuid(uint32_t leaf, uint32_t subleaf,
                         uint32_t *a, uint32_t *b,
                         uint32_t *c, uint32_t *d) {
    __asm__ volatile("cpuid"
        : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
        : "a"(leaf), "c"(subleaf));
}

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static inline void wrmsr(uint32_t msr, uint64_t value) {
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)value),
                     "d"((uint32_t)(value >> 32)));
}

static inline uint32_t lapic_read(uint32_t offset) {
    volatile uint32_t *base = __atomic_load_n(&lapic, __ATOMIC_ACQUIRE);
    return base[offset / 4u];
}

static inline void lapic_write(uint32_t offset, uint32_t value) {
    volatile uint32_t *base = __atomic_load_n(&lapic, __ATOMIC_ACQUIRE);
    base[offset / 4u] = value;
    (void)lapic_read(APIC_TPR);
}

int lapic_init(void) {
    uint32_t a, b, c, d;
    cpuid(1, 0, &a, &b, &c, &d);
    if (!(d & (1u << 9))) return 0;

    uint64_t base = rdmsr(IA32_APIC_BASE_MSR);
    if (base & APIC_BASE_X2APIC) return 0;
    base |= APIC_BASE_ENABLE;
    wrmsr(IA32_APIC_BASE_MSR, base);

    const uint64_t physical = base & 0x000ffffffffff000ull;
    /* The bootstrap page tables identity-map the first 4 GiB. */
    if (physical >= 0x100000000ull) return 0;

    __atomic_store_n(&lapic, (volatile uint32_t *)(uintptr_t)physical,
                     __ATOMIC_RELEASE);
    lapic_write(APIC_TPR, 0);
    lapic_write(APIC_LVT_TIMER, APIC_LVT_MASKED);
    lapic_write(APIC_LVT_THERMAL, APIC_LVT_MASKED);
    lapic_write(APIC_LVT_PERF, APIC_LVT_MASKED);
    lapic_write(APIC_LVT_ERROR, APIC_LVT_MASKED);

    /*
     * Preserve firmware's LINT0/LINT1 routing. In PIC virtual-wire mode,
     * LINT0 may carry ExtINT; masking it would silently stop legacy IRQs.
     */
    lapic_write(APIC_SVR, (1u << 8) | APIC_SPURIOUS_VECTOR);
    __atomic_store_n(&available, 1u, __ATOMIC_RELEASE);
    return 1;
}

int lapic_is_available(void) {
    return __atomic_load_n(&available, __ATOMIC_ACQUIRE) != 0;
}

void lapic_eoi(void) {
    if (lapic_is_available()) lapic_write(APIC_EOI, 0);
}

uint32_t lapic_id(void) {
    return lapic_is_available() ? (lapic_read(APIC_ID) >> 24) & 0xffu : 0xffffffffu;
}

static int lapic_wait_delivery(void) {
    for (uint32_t i = 0; i < 1000000u; ++i) {
        if (!(lapic_read(APIC_ICR_LOW) & APIC_ICR_DELIVERY_PENDING))
            return 0;
        __asm__ volatile("pause");
    }
    return -1;
}

int lapic_send_ipi(uint32_t destination, uint8_t vector) {
    if (!lapic_is_available() || destination > 0xffu || vector < 0x20u)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&icr_lock);
    int result = -1;
    if (lapic_wait_delivery() == 0) {
        lapic_write(APIC_ICR_HIGH, destination << 24);
        lapic_write(APIC_ICR_LOW, vector);
        result = lapic_wait_delivery();
    }
    dnl_spin_unlock_irqrestore(&icr_lock, flags);
    return result;
}

int lapic_send_init(uint32_t destination) {
    if (!lapic_is_available() || destination > 0xffu)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&icr_lock);
    int result = -1;
    if (lapic_wait_delivery() == 0) {
        lapic_write(APIC_ICR_HIGH, destination << 24);
        /* Assert INIT and wait for delivery before starting the hold time. */
        lapic_write(APIC_ICR_LOW, APIC_ICR_INIT |
                    APIC_ICR_LEVEL_ASSERT | APIC_ICR_TRIGGER_LEVEL);
        if (lapic_wait_delivery() == 0) {
            /*
             * Keep INIT asserted before deasserting it. Linux's x86 SMP
             * startup path follows the same assert -> delay -> deassert
             * ordering. Keep the ICR lock held so another sender cannot
             * interleave a different command into this INIT sequence.
             */
            for (volatile uint32_t i = 0;
                 i < APIC_INIT_ASSERT_DELAY_LOOPS; ++i)
                __asm__ volatile("pause");
            lapic_write(APIC_ICR_LOW,
                        APIC_ICR_INIT | APIC_ICR_TRIGGER_LEVEL);
            result = lapic_wait_delivery();
        }
    }
    dnl_spin_unlock_irqrestore(&icr_lock, flags);
    return result;
}

int lapic_send_startup(uint32_t destination, uint8_t startup_vector) {
    if (!lapic_is_available() || destination > 0xffu || startup_vector == 0u)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&icr_lock);
    int result = -1;
    if (lapic_wait_delivery() == 0) {
        lapic_write(APIC_ICR_HIGH, destination << 24);
        lapic_write(APIC_ICR_LOW, APIC_ICR_STARTUP | startup_vector);
        result = lapic_wait_delivery();
    }
    dnl_spin_unlock_irqrestore(&icr_lock, flags);
    return result;
}
