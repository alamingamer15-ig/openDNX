#ifndef DNL_MODULES_SMP_H
#define DNL_MODULES_SMP_H

#include <stdint.h>

/* x86 platform SMP bring-up module. */
int smp_init(const void *rsdp_override, uint32_t rsdp_length);
uint32_t smp_online_count(void);
void smp_ap_entry(uint32_t logical_id, uint64_t stack_top);

#endif
