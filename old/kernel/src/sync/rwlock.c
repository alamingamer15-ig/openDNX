#include "sync/rwlock.h"
void dnl_rwlock_init(dnl_rwlock_t *l){if(l){l->readers=0;l->writer=0;}}
void dnl_rwlock_read_lock(dnl_rwlock_t *l){if(!l)return;for(;;){while(__atomic_load_n(&l->writer,__ATOMIC_ACQUIRE))__asm__ volatile("pause");__atomic_add_fetch(&l->readers,1u,__ATOMIC_ACQUIRE);if(!__atomic_load_n(&l->writer,__ATOMIC_ACQUIRE))return;__atomic_sub_fetch(&l->readers,1u,__ATOMIC_RELEASE);}}
void dnl_rwlock_read_unlock(dnl_rwlock_t *l){if(l)__atomic_sub_fetch(&l->readers,1u,__ATOMIC_RELEASE);}
void dnl_rwlock_write_lock(dnl_rwlock_t *l){if(!l)return;uint32_t expected;for(;;){expected=0;if(__atomic_compare_exchange_n(&l->writer,&expected,1u,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))break;__asm__ volatile("pause");}while(__atomic_load_n(&l->readers,__ATOMIC_ACQUIRE))__asm__ volatile("pause");}
void dnl_rwlock_write_unlock(dnl_rwlock_t *l){if(l)__atomic_store_n(&l->writer,0u,__ATOMIC_RELEASE);}
