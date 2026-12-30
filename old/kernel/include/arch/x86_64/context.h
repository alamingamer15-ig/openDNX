#ifndef DNL_X86_64_CONTEXT_H
#define DNL_X86_64_CONTEXT_H

#include <stdint.h>

/* Must match SAVE_REGISTERS and RESTORE_REGISTERS in isr.S exactly. */
typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rsi, rdi, rbp, rdx, rcx, rbx, rax;
    uint64_t vector;
    uint64_t error_code;
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
} dnl_x86_64_context_t;

#endif
