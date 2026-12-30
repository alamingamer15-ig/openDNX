/* Relocation-free AP startup trampoline copied to physical 0x8000. */
.section .text.ap_trampoline,"ax"
.code16
.global ap_trampoline_start
.global ap_trampoline_end
ap_trampoline_start:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    lgdtl 0x80f0
    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0
    ljmpl $0x08, $0x8000 + (ap_trampoline_pm32 - ap_trampoline_start)

.code32
ap_trampoline_pm32:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl $0x9000, %esi
    movl $1, %eax
    cpuid
    shrl $24, %ebx
    movl $16, %ecx
1:
    cmpl %ebx, 0(%esi)
    je 2f
    addl $32, %esi
    loop 1b
    jmp ap_trampoline_halt32
2:
    movl %cr4, %eax
    orl $(1 << 5), %eax
    movl %eax, %cr4
    movl 16(%esi), %eax
    movl %eax, %cr3
    /* Enable NX on APs too; otherwise NX-marked PTEs are reserved bits. */
    movl $0x80000000, %eax
    cpuid
    cmpl $0x80000001, %eax
    jb 4f
    movl $0x80000001, %eax
    cpuid
    testl $(1 << 20), %edx
    jz 4f
    movl $0xc0000080, %ecx
    rdmsr
    orl $(1 << 11), %eax
    wrmsr
4:
    movl $0xc0000080, %ecx
    rdmsr
    orl $(1 << 8), %eax
    wrmsr
    movl %cr0, %eax
    orl $(1 << 31), %eax
    movl %eax, %cr0
    ljmpl $0x18, $0x8000 + (ap_trampoline_lm64 - ap_trampoline_start)

.code64
ap_trampoline_lm64:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl 4(%esi), %edi
    movq 8(%rsi), %rsp
    andq $-16, %rsp
    subq $8, %rsp
    movq 24(%rsi), %rax
    jmp *%rax

.code32
ap_trampoline_halt32:
    cli
3:  hlt
    jmp 3b

.org ap_trampoline_start + 0xF0
ap_trampoline_gdt_ptr:
    .word ap_trampoline_gdt_end - ap_trampoline_gdt - 1
    .long 0x8000 + (ap_trampoline_gdt - ap_trampoline_start)
.balign 8
ap_trampoline_gdt:
    .quad 0
    .quad 0x00cf9a000000ffff
    .quad 0x00cf92000000ffff
    .quad 0x00af9a000000ffff
ap_trampoline_gdt_end:
ap_trampoline_end:
