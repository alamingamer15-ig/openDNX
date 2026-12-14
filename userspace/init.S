.section .text
.code64
.global _start
.type _start, @function
_start:
    /* execve("/bin/hush", {"hush", "-i", NULL}, {"PATH=/bin", "PS1=openDNX# ", NULL}) */
    subq $64, %rsp
    leaq arg0(%rip), %rax
    movq %rax, 0(%rsp)
    leaq(arg_i)(%rip), %rax
    movq %rax, 8(%rsp)
    movq $0, 16(%rsp)
    leaq env_path(%rip), %rax
    movq %rax, 24(%rsp)
    leaq env_prompt(%rip), %rax
    movq %rax, 32(%rsp)
    movq $0, 40(%rsp)

    leaq hush_path(%rip), %rdi
    movq %rsp, %rsi
    leaq 24(%rsp), %rdx
    movl $59, %eax
    syscall

    /* execve only returns on failure. */
    movl $1, %eax
    movl $2, %edi
    leaq exec_error(%rip), %rsi
    movl $(exec_error_end-exec_error), %edx
    syscall
    movl $231, %eax
    movl $127, %edi
    syscall
1:
    hlt
    jmp 1b
.size _start, .-_start

.section .rodata
hush_path:
    .asciz "/bin/hush"
arg0:
    .asciz "hush"
arg_i:
    .asciz "-i"
env_path:
    .asciz "PATH=/bin"
env_prompt:
    .asciz "PS1=openDNX# "
exec_error:
    .ascii "openDNX init: execve(/bin/hush) failed\n"
exec_error_end:
.section .note.GNU-stack,"",@progbits
