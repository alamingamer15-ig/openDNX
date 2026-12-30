#include "drivers/input/ps2_keyboard.h"
#include "device/device.h"

#define PS2_DATA_PORT 0x60u
#define PS2_STATUS_PORT 0x64u
#define PS2_STATUS_OUTPUT_FULL 0x01u
#define PS2_STATUS_AUXILIARY 0x20u
#define KEYBOARD_QUEUE_SIZE 128u
#define KEYBOARD_QUEUE_MASK (KEYBOARD_QUEUE_SIZE - 1u)

static dnl_device_t keyboard_device;
static uint8_t queue[KEYBOARD_QUEUE_SIZE];
static uint32_t queue_read;
static uint32_t queue_write;
static uint32_t keyboard_ready;
static uint32_t left_shift;
static uint32_t right_shift;
static uint32_t caps_lock;
static uint32_t extended_prefix;
static uint32_t pause_bytes_remaining;
static volatile uint32_t keyboard_lock;

static const uint8_t keymap[128] = {
    [0x01] = 0x1b, [0x02] = '1', [0x03] = '2', [0x04] = '3',
    [0x05] = '4', [0x06] = '5', [0x07] = '6', [0x08] = '7',
    [0x09] = '8', [0x0a] = '9', [0x0b] = '0', [0x0c] = '-',
    [0x0d] = '=', [0x0e] = '\b', [0x0f] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r',
    [0x14] = 't', [0x15] = 'y', [0x16] = 'u', [0x17] = 'i',
    [0x18] = 'o', [0x19] = 'p', [0x1a] = '[', [0x1b] = ']',
    [0x1c] = '\n', [0x1e] = 'a', [0x1f] = 's', [0x20] = 'd',
    [0x21] = 'f', [0x22] = 'g', [0x23] = 'h', [0x24] = 'j',
    [0x25] = 'k', [0x26] = 'l', [0x27] = ';', [0x28] = '\'',
    [0x29] = '`', [0x2b] = '\\', [0x2c] = 'z', [0x2d] = 'x',
    [0x2e] = 'c', [0x2f] = 'v', [0x30] = 'b', [0x31] = 'n',
    [0x32] = 'm', [0x33] = ',', [0x34] = '.', [0x35] = '/',
    [0x39] = ' '
};
static const uint8_t shifted_keymap[128] = {
    [0x01] = 0x1b, [0x02] = '!', [0x03] = '@', [0x04] = '#',
    [0x05] = '$', [0x06] = '%', [0x07] = '^', [0x08] = '&',
    [0x09] = '*', [0x0a] = '(', [0x0b] = ')', [0x0c] = '_',
    [0x0d] = '+', [0x0e] = '\b', [0x0f] = '\t',
    [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R',
    [0x14] = 'T', [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I',
    [0x18] = 'O', [0x19] = 'P', [0x1a] = '{', [0x1b] = '}',
    [0x1c] = '\n', [0x1e] = 'A', [0x1f] = 'S', [0x20] = 'D',
    [0x21] = 'F', [0x22] = 'G', [0x23] = 'H', [0x24] = 'J',
    [0x25] = 'K', [0x26] = 'L', [0x27] = ':', [0x28] = '"',
    [0x29] = '~', [0x2b] = '|', [0x2c] = 'Z', [0x2d] = 'X',
    [0x2e] = 'C', [0x2f] = 'V', [0x30] = 'B', [0x31] = 'N',
    [0x32] = 'M', [0x33] = '<', [0x34] = '>', [0x35] = '?',
    [0x39] = ' '
};

static inline uint8_t port_in8(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
static void lock_keyboard(void) {
    while (__atomic_exchange_n(&keyboard_lock, 1u, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
}
static void unlock_keyboard(void) {
    __atomic_store_n(&keyboard_lock, 0u, __ATOMIC_RELEASE);
}
static void queue_character(uint8_t character) {
    const uint32_t next = (queue_write + 1u) & KEYBOARD_QUEUE_MASK;
    if (next == queue_read) return;
    queue[queue_write] = character;
    queue_write = next;
}
static void translate_scancode(uint8_t scan) {
    if (pause_bytes_remaining) {
        --pause_bytes_remaining;
        return;
    }
    if (scan == 0xe0u) {
        extended_prefix = 1u;
        return;
    }
    if (scan == 0xe1u) {
        extended_prefix = 0;
        pause_bytes_remaining = 5u;
        return;
    }
    if (extended_prefix) {
        extended_prefix = 0;
        return;
    }
    const uint8_t code = scan & 0x7fu;
    const uint32_t released = (scan & 0x80u) != 0;
    if (code == 0x2au) { left_shift = !released; return; }
    if (code == 0x36u) { right_shift = !released; return; }
    if (code == 0x3au && !released) { caps_lock ^= 1u; return; }
    if (released) return;

    const uint32_t shifted = left_shift || right_shift;
    uint8_t character = shifted ? shifted_keymap[code] : keymap[code];
    if (caps_lock && code >= 0x10u && code <= 0x32u) {
        const uint8_t lower = keymap[code];
        if (lower >= 'a' && lower <= 'z')
            character = shifted ? lower : (uint8_t)(lower - 'a' + 'A');
    }
    if (character) queue_character(character);
}
void dnl_ps2_keyboard_poll(void) {
    if (!keyboard_ready) return;
    lock_keyboard();
    for (uint32_t i = 0; i < 32u; ++i) {
        const uint8_t status = port_in8(PS2_STATUS_PORT);
        if (!(status & PS2_STATUS_OUTPUT_FULL)) break;
        const uint8_t value = port_in8(PS2_DATA_PORT);
        if (!(status & PS2_STATUS_AUXILIARY))
            translate_scancode(value);
    }
    unlock_keyboard();
}
int dnl_ps2_keyboard_try_getc(uint8_t *character) {
    if (!keyboard_ready || !character) return -1;
    dnl_ps2_keyboard_poll();
    lock_keyboard();
    if (queue_read == queue_write) {
        unlock_keyboard();
        return 0;
    }
    *character = queue[queue_read];
    queue_read = (queue_read + 1u) & KEYBOARD_QUEUE_MASK;
    unlock_keyboard();
    return 1;
}
int dnl_ps2_keyboard_getc(uint8_t *character) {
    if (!character) return -1;
    for (;;) {
        const int result = dnl_ps2_keyboard_try_getc(character);
        if (result != 0) return result < 0 ? -1 : 0;
        __asm__ volatile("pause");
    }
}
int64_t dnl_ps2_keyboard_read(void *buffer, size_t length) {
    if (!keyboard_ready || (!buffer && length)) return -1;
    uint8_t *bytes = (uint8_t *)buffer;
    for (size_t i = 0; i < length; ++i)
        if (dnl_ps2_keyboard_getc(&bytes[i]) != 0)
            return i ? (int64_t)i : -1;
    return (int64_t)length;
}
static int64_t keyboard_device_read(dnl_device_t *device, uint64_t offset,
                                    void *buffer, uint64_t length) {
    (void)device;
    (void)offset;
    if (length > (uint64_t)INT64_MAX || length > (uint64_t)SIZE_MAX)
        return -1;
    return dnl_ps2_keyboard_read(buffer, (size_t)length);
}
static const dnl_device_ops_t keyboard_device_ops = {
    .read = keyboard_device_read
};
int dnl_ps2_keyboard_init(void) {
    if (keyboard_ready) return -1;
    if (port_in8(PS2_STATUS_PORT) == 0xffu) return -1;
    keyboard_ready = 1u;
    if (dnl_device_init(&keyboard_device, "keyboard0",
            DNL_DEVICE_CLASS_INPUT, &keyboard_device_ops, 0) != 0 ||
        dnl_device_register(&keyboard_device) != 0) {
        keyboard_ready = 0;
        return -1;
    }
    return 0;
}
