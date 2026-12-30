#ifndef DNL_X86_64_APIC_H
#define DNL_X86_64_APIC_H

#include <stdint.h>

int lapic_init(void);
int lapic_is_available(void);
void lapic_eoi(void);
uint32_t lapic_id(void);
int lapic_send_ipi(uint32_t apic_id, uint8_t vector);
int lapic_send_init(uint32_t apic_id);
int lapic_send_startup(uint32_t apic_id, uint8_t startup_vector);

#endif
