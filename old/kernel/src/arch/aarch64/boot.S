/*
 * AArch64 Image entry for QEMU virt. The 64-byte header follows the
 * arm64 Image container format; no Linux code is used.
 */
.section .text.boot,"ax"
.balign 8
.global _start
.type _start, %function
_start:
    b arm64_entry
    .word 0xd503201f
    .quad 0x0000000000080000
    .quad __image_size
    .quad 0
    .quad 0
    .quad 0
    .quad 0
    .word 0x644d5241
    .word 0
arm64_entry:
    msr daifset, #0xf
    ldr x0, =arm64_boot_stack_top
    mov sp, x0
    bl arm64_kernel_main
1:
    wfe
    b 1b
.section .bss,"aw",%nobits
.balign 16
arm64_boot_stack:
    .skip 16384
arm64_boot_stack_top:

.section .note.GNU-stack,"",%progbits
