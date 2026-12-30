#ifndef DNL_SYNC_SPINLOCK_H
#define DNL_SYNC_SPINLOCK_H
#include <stdint.h>
typedef struct { volatile uint32_t value; } dnl_spinlock_t;
#define DNL_SPINLOCK_INITIALIZER {0u}
void dnl_spinlock_init(dnl_spinlock_t *lock);
uint64_t dnl_spin_lock_irqsave(dnl_spinlock_t *lock);
void dnl_spin_unlock_irqrestore(dnl_spinlock_t *lock,uint64_t flags);
#endif
