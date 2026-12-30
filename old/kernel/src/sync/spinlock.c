#include "sync/spinlock.h"

void dnl_spinlock_init(dnl_spinlock_t *lock) {
    if (lock)
        __atomic_store_n(&lock->value, 0u, __ATOMIC_RELAXED);
}

uint64_t dnl_spin_lock_irqsave(dnl_spinlock_t *lock) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    if (!lock)
        return flags;
    for (;;) {
        while (__atomic_load_n(&lock->value, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&lock->value, &expected, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return flags;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}

void dnl_spin_unlock_irqrestore(dnl_spinlock_t *lock, uint64_t flags) {
    if (lock)
        __atomic_store_n(&lock->value, 0u, __ATOMIC_RELEASE);
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}
