/* x86_64 ring-3 transition and a tiny position-independent user test. */
.section .text
.code64
.global dnl_x86_64_enter_user_mode
.type dnl_x86_64_enter_user_mode, @function
dnl_x86_64_enter_user_mode:
    cli
    cld
    movw $0x1b, %ax
    movw %ax, %ds
    movw %ax, %es
    xorw %ax, %ax
    movw %ax, %fs
    movw %ax, %gs
    pushq $0x1b
    pushq %rsi
    pushq $0x202
    pushq $0x23
    pushq %rdi
    iretq
.size dnl_x86_64_enter_user_mode, .-dnl_x86_64_enter_user_mode


.global dnl_x86_64_enter_user_context
.type dnl_x86_64_enter_user_context, @function
dnl_x86_64_enter_user_context:
    cli
    cld
    movq %rdi, %rax
    movw $0x1b, %dx
    movw %dx, %ds
    movw %dx, %es
    movq 0(%rax), %r11
    movq 8(%rax), %rcx
    movq 24(%rax), %rdi
    movq 32(%rax), %rsi
    movq 40(%rax), %rdx
    movq 48(%rax), %r10
    movq 56(%rax), %r8
    movq 64(%rax), %r9
    movq 72(%rax), %rbx
    movq 80(%rax), %rbp
    movq 88(%rax), %r12
    movq 96(%rax), %r13
    movq 104(%rax), %r14
    movq 112(%rax), %r15
    movq 120(%rax), %rsp
    swapgs
    movq 16(%rax), %rax
    sysretq
.size dnl_x86_64_enter_user_context, .-dnl_x86_64_enter_user_context

.section .rodata.user_test,"a"
.balign 16
.global dnl_user_test_start
.global dnl_user_test_end
dnl_user_test_start:
    movq $0x12345678, -8(%rsp)
    movl $39, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 4(%rdi)

    /* Linux write(1, message, 16). */
    movl $1, %edi
    leaq .Luser_write_message(%rip), %rsi
    movl $.Luser_write_message_end-.Luser_write_message, %edx
    movl $1, %eax
    syscall
    movabsq $0x0000000100001008, %rdi
    movl %eax, (%rdi)

    /* Linux getppid(110). */
    movl $110, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 12(%rdi)

    /* Linux gettid(186). */
    movl $186, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 16(%rdi)

    /* Linux uname(63). */
    movabsq $0x0000000100001100, %rdi
    movl $63, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 20(%rdi)

    /* Linux getcpu(309). */
    movabsq $0x0000000100001180, %rdi
    leaq 4(%rdi), %rsi
    xorl %edx, %edx
    movl $309, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 24(%rdi)
    movabsq $0x0000000100001180, %rsi
    movl (%rsi), %eax
    movl %eax, 28(%rdi)
    movl 4(%rsi), %eax
    movl %eax, 32(%rdi)

    /* Linux clock_gettime(CLOCK_MONOTONIC, ...). */
    movl $1, %edi
    movabsq $0x0000000100001200, %rsi
    movl $228, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 36(%rdi)

    /* Linux open(2): create a RAM-backed file. */
    leaq .Luser_fs_path(%rip), %rdi
    movl $0x42, %esi
    movl $0644, %edx
    movl $2, %eax
    syscall
    movl %eax, %ebx
    movabsq $0x0000000100001000, %rdi
    movl %eax, 40(%rdi)

    /* Linux write(1): store six bytes in the file. */
    movl %ebx, %edi
    leaq .Luser_fs_payload(%rip), %rsi
    movl $6, %edx
    movl $1, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 44(%rdi)

    /* Linux lseek(8): rewind to the beginning. */
    movl %ebx, %edi
    xorl %esi, %esi
    xorl %edx, %edx
    movl $8, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 48(%rdi)

    /* Linux read(0): read the bytes back into user memory. */
    movl %ebx, %edi
    movabsq $0x0000000100001300, %rsi
    movl $6, %edx
    xorl %eax, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 52(%rdi)

    /* Linux close(3), then unlink(87). */
    movl %ebx, %edi
    movl $3, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 56(%rdi)
    leaq .Luser_fs_path(%rip), %rdi
    movl $87, %eax
    syscall
    movabsq $0x0000000100001000, %rdi
    movl %eax, 60(%rdi)

    movabsq $0x0000000100001000, %rdi
1:
    incl (%rdi)
    pause
    jmp 1b
.Luser_write_message:
    .ascii "RING3: WRITE OK\n"
.Luser_write_message_end:
.Luser_fs_path:
    .asciz "/tmp/ring3-test"
.Luser_fs_payload:
    .ascii "FS-OK\n"
dnl_user_test_end:

.section .note.GNU-stack,"",@progbits
