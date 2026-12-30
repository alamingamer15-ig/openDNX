#ifndef DNL_DRIVERS_INPUT_PS2_KEYBOARD_H
#define DNL_DRIVERS_INPUT_PS2_KEYBOARD_H

#include <stddef.h>
#include <stdint.h>

/* Polling AT/PS/2 keyboard driver using translated set-1 scan codes. */
int dnl_ps2_keyboard_init(void);
int dnl_ps2_keyboard_try_getc(uint8_t *character);
int dnl_ps2_keyboard_getc(uint8_t *character);
int64_t dnl_ps2_keyboard_read(void *buffer, size_t length);
void dnl_ps2_keyboard_poll(void);

#endif
