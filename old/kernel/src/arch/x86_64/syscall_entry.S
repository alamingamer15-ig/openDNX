/* Native Linux x86-64 SYSCALL entry. */
.section .text
.code64
.global dnl_x86_64_syscall_entry
.type dnl_x86_64_syscall_entry, @function
.extern dnl_x86_64_syscall_dispatch

dnl_x86_64_syscall_entry:
    swapgs
    movq %rsp, %gs:48
    movq %gs:16, %rsp
    pushq %gs:48

    /* Frame layout matches dnl_x86_64_syscall_frame_t. */
    pushq %r15
    pushq %r14
    pushq %r13
    pushq %r12
    pushq %rbp
    pushq %rbx
    pushq %r9
    pushq %r8
    pushq %r10
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rax
    pushq %rcx
    pushq %r11

    movq %rsp, %rdi
    movq %rsp, %r12
    andq $-16, %rsp
    call dnl_x86_64_syscall_dispatch
    movq %r12, %rsp

    /* Replace the saved syscall number with the Linux return value. */
    movq %rax, 16(%rsp)
    popq %r11
    popq %rcx
    popq %rax
    popq %rdi
    popq %rsi
    popq %rdx
    popq %r10
    popq %r8
    popq %r9
    popq %rbx
    popq %rbp
    popq %r12
    popq %r13
    popq %r14
    popq %r15

    movq (%rsp), %rsp
    swapgs
    sysretq
.size dnl_x86_64_syscall_entry, .-dnl_x86_64_syscall_entry
.section .note.GNU-stack,"",@progbits
