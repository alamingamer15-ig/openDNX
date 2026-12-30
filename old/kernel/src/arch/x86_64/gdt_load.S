/* Load the runtime GDT, reload segment registers, and activate the TSS. */
.section .text
.code64
.global dnl_x86_64_load_gdt
.type dnl_x86_64_load_gdt, @function
dnl_x86_64_load_gdt:
    lgdt (%rdi)
    pushq $0x08
    leaq 1f(%rip), %rax
    pushq %rax
    lretq
1:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    xorw %ax, %ax
    movw %ax, %fs
    movw %ax, %gs
    movw $0x28, %ax
    ltr %ax
    ret
.size dnl_x86_64_load_gdt, .-dnl_x86_64_load_gdt
