#ifndef DNL_COMPAT_LINUX_ATOMIC_H
#define DNL_COMPAT_LINUX_ATOMIC_H

#include <stdint.h>

typedef struct { volatile int counter; } atomic_t;
typedef struct { volatile int64_t counter; } atomic64_t;

static inline int atomic_read(const atomic_t *value) {
    return __atomic_load_n(&value->counter, __ATOMIC_SEQ_CST);
}
static inline void atomic_set(atomic_t *value, int next) {
    __atomic_store_n(&value->counter, next, __ATOMIC_SEQ_CST);
}
static inline void atomic_add(int amount, atomic_t *value) {
    (void)__atomic_fetch_add(&value->counter, amount, __ATOMIC_SEQ_CST);
}
static inline void atomic_sub(int amount, atomic_t *value) {
    (void)__atomic_fetch_sub(&value->counter, amount, __ATOMIC_SEQ_CST);
}
static inline void atomic_inc(atomic_t *value) { atomic_add(1, value); }
static inline void atomic_dec(atomic_t *value) { atomic_sub(1, value); }
static inline int atomic_inc_return(atomic_t *value) {
    return __atomic_add_fetch(&value->counter, 1, __ATOMIC_SEQ_CST);
}
static inline int atomic_dec_return(atomic_t *value) {
    return __atomic_sub_fetch(&value->counter, 1, __ATOMIC_SEQ_CST);
}
static inline int atomic_dec_and_test(atomic_t *value) {
    return atomic_dec_return(value) == 0;
}
static inline int atomic_add_return(int amount, atomic_t *value) {
    return __atomic_add_fetch(&value->counter, amount, __ATOMIC_SEQ_CST);
}
static inline int atomic_cmpxchg(atomic_t *value, int old, int next) {
    __atomic_compare_exchange_n(&value->counter, &old, next, 0,
                                __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return old;
}
static inline int atomic_xchg(atomic_t *value, int next) {
    return __atomic_exchange_n(&value->counter, next, __ATOMIC_SEQ_CST);
}
static inline int64_t atomic64_read(const atomic64_t *value) {
    return __atomic_load_n(&value->counter, __ATOMIC_SEQ_CST);
}
static inline void atomic64_set(atomic64_t *value, int64_t next) {
    __atomic_store_n(&value->counter, next, __ATOMIC_SEQ_CST);
}
static inline int64_t atomic64_add_return(int64_t amount, atomic64_t *value) {
    return __atomic_add_fetch(&value->counter, amount, __ATOMIC_SEQ_CST);
}
static inline int64_t atomic64_cmpxchg(atomic64_t *value, int64_t old,
                                       int64_t next) {
    __atomic_compare_exchange_n(&value->counter, &old, next, 0,
                                __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return old;
}

#endif
