/* 32-bit Multiboot2 entry. GRUB enters in 32-bit protected mode. */
.section .multiboot2,"a"
.balign 8
mb2_header:
    .long 0xe85250d6
    .long 0
    .long mb2_header_end - mb2_header
    .long -(0xe85250d6 + (mb2_header_end - mb2_header))
    .short 0
    .short 0
    .long 8
mb2_header_end:
.section .text.boot,"ax"
.code32
.global _start
.type _start, @function
.extern i686_kernel_main
_start:
    cli
    cld
    movl $i686_boot_stack_top, %esp
    andl $-16, %esp
    pushl %ebx
    pushl %eax
    call i686_kernel_main
1:
    cli
    hlt
    jmp 1b
.section .bss
.balign 16
i686_boot_stack:
    .skip 16384
i686_boot_stack_top:
