#ifndef DNL_COMPAT_LINUX_INTERRUPT_H
#define DNL_COMPAT_LINUX_INTERRUPT_H

#include <stdint.h>

typedef enum {
    IRQ_NONE = 0,
    IRQ_HANDLED = 1,
    IRQ_WAKE_THREAD = 2
} irqreturn_t;

typedef irqreturn_t (*irq_handler_t)(int irq, void *dev_id);

#define IRQF_SHARED 0x00000080ul

/* Legacy PIC subset: threaded handlers use the system workqueue; no MSI/MSI-X. */
int request_irq(unsigned int irq, irq_handler_t handler,
                unsigned long flags, const char *name, void *dev_id);
int request_threaded_irq(unsigned int irq, irq_handler_t handler,
                         irq_handler_t thread_fn, unsigned long flags,
                         const char *name, void *dev_id);
void free_irq(unsigned int irq, void *dev_id);
void synchronize_irq(unsigned int irq);

#endif
