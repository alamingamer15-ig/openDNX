#ifndef DNL_IPC_PORT_H
#define DNL_IPC_PORT_H
#include <stdint.h>
#include "kernel/object.h"
#include "sync/wait_queue.h"
#include "sync/spinlock.h"
#define DNL_PORT_CAPACITY 16u
#define DNL_PORT_MESSAGE_BYTES 64u
typedef struct { uint32_t type; uint32_t length; uint8_t data[DNL_PORT_MESSAGE_BYTES]; } dnl_message_t;
typedef struct {
 dnl_kernel_object_t object; dnl_message_t messages[DNL_PORT_CAPACITY];
 uint32_t head,count; dnl_wait_queue_t receivers; dnl_spinlock_t lock;
} dnl_port_t;
void dnl_port_init(dnl_port_t *port);
int dnl_port_send(dnl_port_t *port,const dnl_message_t *message);
int dnl_port_receive(dnl_port_t *port,dnl_message_t *message);
#endif
