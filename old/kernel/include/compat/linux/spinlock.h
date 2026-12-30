#ifndef DNL_COMPAT_LINUX_SPINLOCK_H
#define DNL_COMPAT_LINUX_SPINLOCK_H

#include "types.h"
#include "sync/spinlock.h"

typedef dnl_spinlock_t spinlock_t;
typedef dnl_spinlock_t raw_spinlock_t;

#define DEFINE_SPINLOCK(name) spinlock_t name = DNL_SPINLOCK_INITIALIZER
#define DEFINE_RAW_SPINLOCK(name) raw_spinlock_t name = DNL_SPINLOCK_INITIALIZER
#define spin_lock_init(lock) dnl_spinlock_init(lock)
#define raw_spin_lock_init(lock) dnl_spinlock_init(lock)
#define spin_lock_irqsave(lock, flags) \
    do { (flags) = dnl_spin_lock_irqsave((lock)); } while (0)
#define spin_unlock_irqrestore(lock, flags) \
    dnl_spin_unlock_irqrestore((lock), (flags))
#define raw_spin_lock_irqsave(lock, flags) spin_lock_irqsave((lock), (flags))
#define raw_spin_unlock_irqrestore(lock, flags) \
    spin_unlock_irqrestore((lock), (flags))

/* Plain spin_lock deliberately does not mask local interrupts. */
static inline void spin_lock(spinlock_t *lock) {
    while (__atomic_exchange_n(&lock->value, 1u, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&lock->value, __ATOMIC_RELAXED))
            __asm__ volatile("pause");
    }
}
static inline void spin_unlock(spinlock_t *lock) {
    __atomic_store_n(&lock->value, 0u, __ATOMIC_RELEASE);
}
static inline int spin_trylock(spinlock_t *lock) {
    uint32_t expected = 0;
    return __atomic_compare_exchange_n(&lock->value, &expected, 1u, 0,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static inline int spin_is_locked(const spinlock_t *lock) {
    return __atomic_load_n(&lock->value, __ATOMIC_RELAXED) != 0u;
}

#define raw_spin_lock(lock) spin_lock(lock)
#define raw_spin_unlock(lock) spin_unlock(lock)
#define raw_spin_trylock(lock) spin_trylock(lock)
#define raw_spin_is_locked(lock) spin_is_locked(lock)

#endif
