#ifndef DNL_CPU_SCHEDULER_H
#define DNL_CPU_SCHEDULER_H

#include <stdint.h>

#define DNL_CPU_MAX 64u

void cpu_scheduler_init(uint64_t online_mask);
int cpu_scheduler_choose(uint64_t affinity_mask);
uint64_t cpu_scheduler_online_mask(void);

#endif
