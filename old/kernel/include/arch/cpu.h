#ifndef DNL_ARCH_CPU_H
#define DNL_ARCH_CPU_H

#include <stdint.h>

/* Small architecture contract used by shared kernel code. */
typedef uintptr_t dnl_irq_state_t;

dnl_irq_state_t dnl_cpu_irq_save(void);
void dnl_cpu_irq_restore(dnl_irq_state_t state);
void dnl_cpu_relax(void);
_Noreturn void dnl_cpu_halt(void);
void dnl_cpu_memory_barrier(void);

#endif
