#ifndef DNL_X86_64_GDT_H
#define DNL_X86_64_GDT_H

#include <stdint.h>

void gdt_init(void);
int gdt_init_cpu(uint32_t logical_id, uint64_t kernel_stack_top);
void gdt_set_kernel_stack(uint64_t stack_top);

#endif
