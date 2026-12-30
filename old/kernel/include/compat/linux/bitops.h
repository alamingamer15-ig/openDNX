#ifndef DNL_COMPAT_LINUX_BITOPS_H
#define DNL_COMPAT_LINUX_BITOPS_H

#include <stdint.h>

#define BIT(nr) (1ul << (nr))
#define BIT_ULL(nr) (1ull << (nr))
#define GENMASK(high, low) (((~0ul) - (1ul << (low)) + 1ul) & \
                            (~0ul >> (sizeof(unsigned long) * 8u - 1u - (high))))
#define BITS_PER_LONG ((unsigned int)(sizeof(unsigned long) * 8u))

static inline void set_bit(unsigned int nr, volatile unsigned long *address) {
    (void)__atomic_fetch_or(&address[nr / BITS_PER_LONG],
                            1ul << (nr % BITS_PER_LONG), __ATOMIC_SEQ_CST);
}
static inline void clear_bit(unsigned int nr,
                             volatile unsigned long *address) {
    (void)__atomic_fetch_and(&address[nr / BITS_PER_LONG],
        ~(1ul << (nr % BITS_PER_LONG)), __ATOMIC_SEQ_CST);
}
static inline int test_bit(unsigned int nr,
                           const volatile unsigned long *address) {
    return (__atomic_load_n(&address[nr / BITS_PER_LONG], __ATOMIC_SEQ_CST) >>
            (nr % BITS_PER_LONG)) & 1ul;
}
static inline int test_and_set_bit(unsigned int nr,
                                   volatile unsigned long *address) {
    return !!(__atomic_fetch_or(&address[nr / BITS_PER_LONG],
        1ul << (nr % BITS_PER_LONG), __ATOMIC_SEQ_CST) &
        (1ul << (nr % BITS_PER_LONG)));
}
static inline int test_and_clear_bit(unsigned int nr,
                                     volatile unsigned long *address) {
    return !!(__atomic_fetch_and(&address[nr / BITS_PER_LONG],
        ~(1ul << (nr % BITS_PER_LONG)), __ATOMIC_SEQ_CST) &
        (1ul << (nr % BITS_PER_LONG)));
}

#endif
