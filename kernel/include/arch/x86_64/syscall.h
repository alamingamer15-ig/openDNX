#ifndef DNL_X86_64_SYSCALL_H
#define DNL_X86_64_SYSCALL_H

#include <stdint.h>

typedef struct {
    uint64_t r11;
    uint64_t rcx;
    uint64_t rax;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rdx;
    uint64_t r10;
    uint64_t r8;
    uint64_t r9;
    uint64_t rbx;
    uint64_t rbp;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
    uint64_t user_rsp;
} dnl_x86_64_syscall_frame_t;

int syscall_init_cpu(uint32_t logical_id);
int64_t dnl_x86_64_syscall_dispatch(dnl_x86_64_syscall_frame_t *frame);

#endif
