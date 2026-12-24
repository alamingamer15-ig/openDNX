.text
.global _start

/* Static x86-64 Linux ELF64 smoke-test app built for openDNX (0x100000000).
 * Exercises arch_prctl, set_tid_address, getcwd, ioctl(TIOCGWINSZ),
 * writev, and exit_group. */
_start:
    /* set_tid_address(NULL) */
    mov $218, %rax
    xor %rdi, %rdi
    syscall

    /* arch_prctl(ARCH_SET_FS, tls_slot) */
    mov $158, %rax
    mov $0x1002, %rdi
    lea tls_slot(%rip), %rsi
    syscall

    /* getcwd(cwd_buf, 64) */
    mov $79, %rax
    lea cwd_buf(%rip), %rdi
    mov $64, %rsi
    syscall

    /* ioctl(1, TIOCGWINSZ, winsize_buf) */
    mov $16, %rax
    mov $1, %rdi
    mov $0x5413, %rsi
    lea winsize_buf(%rip), %rdx
    syscall

    /* writev(1, iov, 3) -> "openDNX ELF64 cwd=" + "/" + "\n" */
    mov $20, %rax
    mov $1, %rdi
    lea iov(%rip), %rsi
    mov $3, %rdx
    syscall

    /* exit_group(0) */
    mov $231, %rax
    xor %rdi, %rdi
    syscall

.section .rodata
msg_prefix:
    .ascii "openDNX ELF64 cwd="
msg_prefix_end:
msg_nl:
    .ascii "\n"
iov:
    .quad msg_prefix
    .quad msg_prefix_end - msg_prefix
    .quad cwd_buf
    .quad 1
    .quad msg_nl
    .quad 1

.section .bss
.balign 16
tls_slot:
    .skip 64
cwd_buf:
    .skip 64
winsize_buf:
    .skip 8
