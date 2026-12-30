#ifndef DNL_X86_64_USER_MODE_H
#define DNL_X86_64_USER_MODE_H

#include <stdint.h>

_Noreturn void dnl_x86_64_enter_user_mode(uint64_t entry, uint64_t stack);

extern const uint8_t dnl_user_test_start[];
extern const uint8_t dnl_user_test_end[];

#endif
