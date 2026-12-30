#include "ipc/port.h"
#include "sched/task.h"

void dnl_port_init(dnl_port_t *port) {
    if (!port)
        return;
    dnl_object_init(&port->object, DNL_OBJECT_PORT, 0);
    port->head = 0;
    port->count = 0;
    dnl_spinlock_init(&port->lock);
    wait_queue_init(&port->receivers);
}

int dnl_port_send(dnl_port_t *port, const dnl_message_t *message) {
    if (!port || !message || message->length > DNL_PORT_MESSAGE_BYTES)
        return -1;
    const uint64_t flags = dnl_spin_lock_irqsave(&port->lock);
    if (port->count == DNL_PORT_CAPACITY) {
        dnl_spin_unlock_irqrestore(&port->lock, flags);
        return -2;
    }
    const uint32_t tail = (port->head + port->count) % DNL_PORT_CAPACITY;
    port->messages[tail] = *message;
    ++port->count;
    (void)wait_queue_wake_one(&port->receivers);
    dnl_spin_unlock_irqrestore(&port->lock, flags);
    return 0;
}

int dnl_port_receive(dnl_port_t *port, dnl_message_t *message) {
    if (!port || !message)
        return -1;
    for (;;) {
        const uint64_t flags = dnl_spin_lock_irqsave(&port->lock);
        if (port->count) {
            *message = port->messages[port->head];
            port->head = (port->head + 1u) % DNL_PORT_CAPACITY;
            --port->count;
            dnl_spin_unlock_irqrestore(&port->lock, flags);
            return 0;
        }
        const int result = wait_queue_prepare_sleep(&port->receivers);
        dnl_spin_unlock_irqrestore(&port->lock, flags);
        if (result != 0)
            return -1;
        scheduler_yield();
    }
}
