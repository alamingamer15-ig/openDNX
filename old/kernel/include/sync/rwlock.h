#ifndef DNL_SYNC_RWLOCK_H
#define DNL_SYNC_RWLOCK_H
#include <stdint.h>
typedef struct { volatile uint32_t readers; volatile uint32_t writer; } dnl_rwlock_t;
void dnl_rwlock_init(dnl_rwlock_t *lock);
void dnl_rwlock_read_lock(dnl_rwlock_t *lock);
void dnl_rwlock_read_unlock(dnl_rwlock_t *lock);
void dnl_rwlock_write_lock(dnl_rwlock_t *lock);
void dnl_rwlock_write_unlock(dnl_rwlock_t *lock);
#endif
