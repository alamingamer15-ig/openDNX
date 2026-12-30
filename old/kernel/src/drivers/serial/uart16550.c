#include "drivers/serial/uart16550.h"
#include "device/device.h"

#define UART_RBR 0u
#define UART_THR 0u
#define UART_IER 1u
#define UART_FCR 2u
#define UART_LCR 3u
#define UART_MCR 4u
#define UART_LSR 5u
#define UART_DLL 0u
#define UART_DLM 1u

#define UART_LSR_DATA_READY 0x01u
#define UART_LSR_THR_EMPTY  0x20u
#define UART_LCR_DLAB       0x80u
#define UART_LCR_8N1        0x03u
#define UART_MCR_DTR_RTS_OUT2 0x0bu
#define UART_FCR_ENABLE_CLEAR  0xc7u

static uint16_t uart_base;
static uint32_t uart_ready;
static volatile uint32_t uart_lock;
static dnl_device_t uart_device;

static inline void port_out8(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}
static inline uint8_t port_in8(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
static void lock_uart(void) {
    while (__atomic_exchange_n(&uart_lock, 1u, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
}
static void unlock_uart(void) {
    __atomic_store_n(&uart_lock, 0u, __ATOMIC_RELEASE);
}
static int uart_wait_transmit(void) {
    if (!uart_ready) return -1;
    while ((port_in8(uart_base + UART_LSR) & UART_LSR_THR_EMPTY) == 0)
        __asm__ volatile("pause");
    return 0;
}
int dnl_uart16550_putc(uint8_t value) {
    if (!uart_ready) return -1;
    lock_uart();
    if (uart_wait_transmit() != 0) {
        unlock_uart();
        return -1;
    }
    port_out8(uart_base + UART_THR, value);
    unlock_uart();
    return 0;
}
int dnl_uart16550_try_getc(uint8_t *value) {
    if (!uart_ready || !value) return -1;
    lock_uart();
    if ((port_in8(uart_base + UART_LSR) & UART_LSR_DATA_READY) == 0) {
        unlock_uart();
        return 0;
    }
    *value = port_in8(uart_base + UART_RBR);
    unlock_uart();
    return 1;
}
int dnl_uart16550_getc(uint8_t *value) {
    if (!uart_ready || !value) return -1;
    for (;;) {
        const int result = dnl_uart16550_try_getc(value);
        if (result != 0) return result < 0 ? -1 : 0;
        __asm__ volatile("pause");
    }
}
int64_t dnl_uart16550_write(const void *buffer, size_t length) {
    if (!uart_ready || (!buffer && length)) return -1;
    const uint8_t *bytes = (const uint8_t *)buffer;
    lock_uart();
    for (size_t i = 0; i < length; ++i) {
        while ((port_in8(uart_base + UART_LSR) & UART_LSR_THR_EMPTY) == 0)
            __asm__ volatile("pause");
        port_out8(uart_base + UART_THR, bytes[i]);
    }
    unlock_uart();
    return (int64_t)length;
}
int64_t dnl_uart16550_read(void *buffer, size_t length) {
    if (!uart_ready || (!buffer && length)) return -1;
    uint8_t *bytes = (uint8_t *)buffer;
    for (size_t i = 0; i < length; ++i)
        if (dnl_uart16550_getc(&bytes[i]) != 0)
            return i ? (int64_t)i : -1;
    return (int64_t)length;
}
static int64_t device_read(dnl_device_t *device, uint64_t offset,
                       void *buffer, uint64_t length) {
    (void)device;
    (void)offset;
    if (length > (uint64_t)INT64_MAX || length > (uint64_t)SIZE_MAX)
        return -1;
    return dnl_uart16550_read(buffer, (size_t)length);
}
static int64_t device_write(dnl_device_t *device, uint64_t offset,
                        const void *buffer, uint64_t length) {
    (void)device;
    (void)offset;
    if (length > (uint64_t)INT64_MAX || length > (uint64_t)SIZE_MAX)
        return -1;
    const int64_t written = dnl_uart16550_write(buffer, (size_t)length);
    return written;
}
static const dnl_device_ops_t uart_device_ops = {
    .read = device_read,
    .write = device_write
};
int dnl_uart16550_init(uint16_t base_port, uint32_t input_clock_hz,
                       uint32_t baud_rate) {
    if (uart_ready || !base_port || !input_clock_hz || !baud_rate)
        return -1;
    const uint32_t denominator = baud_rate * 16u;
    if (denominator / 16u != baud_rate || input_clock_hz < denominator)
        return -1;
    const uint32_t divisor = input_clock_hz / denominator;
    if (!divisor || divisor > 0xffffu)
        return -1;

    uart_base = base_port;
    port_out8(uart_base + UART_IER, 0x00u);
    port_out8(uart_base + UART_LCR, UART_LCR_DLAB);
    port_out8(uart_base + UART_DLL, (uint8_t)(divisor & 0xffu));
    port_out8(uart_base + UART_DLM, (uint8_t)((divisor >> 8) & 0xffu));
    port_out8(uart_base + UART_LCR, UART_LCR_8N1);
    port_out8(uart_base + UART_FCR, UART_FCR_ENABLE_CLEAR);
    port_out8(uart_base + UART_MCR, UART_MCR_DTR_RTS_OUT2);

    uart_ready = 1u;
    if (dnl_device_init(&uart_device, "ttyS0",
            DNL_DEVICE_CLASS_CHARACTER, &uart_device_ops, 0) != 0 ||
        dnl_device_register(&uart_device) != 0) {
        uart_ready = 0;
        uart_base = 0;
        return -1;
    }
    return 0;
}
