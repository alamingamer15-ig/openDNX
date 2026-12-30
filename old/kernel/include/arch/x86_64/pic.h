#ifndef DNL_X86_64_PIC_H
#define DNL_X86_64_PIC_H

#include <stdint.h>

void pic_init(void);
void pic_unmask_irq(uint8_t irq);
void pic_mask_irq(uint8_t irq);
void pic_send_eoi(uint8_t irq);
int pic_is_spurious(uint8_t irq);

#endif
