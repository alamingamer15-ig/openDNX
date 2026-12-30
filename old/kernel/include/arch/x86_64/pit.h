#ifndef DNL_X86_64_PIT_H
#define DNL_X86_64_PIT_H

#include <stdint.h>

#define PIT_FREQUENCY 100u

void pit_init(void);
uint64_t pit_get_ticks(void);

#endif
