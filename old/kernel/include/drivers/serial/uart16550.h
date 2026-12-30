#ifndef DNL_DRIVERS_SERIAL_UART16550_H
#define DNL_DRIVERS_SERIAL_UART16550_H

#include <stddef.h>
#include <stdint.h>

/* Polling 8250/16550-compatible UART interface. Port I/O is x86-only. */
int dnl_uart16550_init(uint16_t base_port, uint32_t input_clock_hz,
                       uint32_t baud_rate);
int dnl_uart16550_putc(uint8_t value);
int dnl_uart16550_getc(uint8_t *value);
int dnl_uart16550_try_getc(uint8_t *value);
int64_t dnl_uart16550_write(const void *buffer, size_t length);
int64_t dnl_uart16550_read(void *buffer, size_t length);

#endif
