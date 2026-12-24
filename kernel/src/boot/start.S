/* GRUB enters Multiboot2 kernels in 32-bit protected mode. */
.section .multiboot2,"a"
.balign 8
multiboot2_header:
    .long 0xe85250d6
    .long 0
    .long multiboot2_header_end - multiboot2_header
    .long -(0xe85250d6 + (multiboot2_header_end - multiboot2_header))
    .short 5
    .short 0
    .long 20
    .long 800
    .long 600
    .long 32
    .balign 8
    /* Request both legacy and extended ACPI RSDP boot-information tags. */
    .short 1
    .short 0
    .long 16
    .long 14
    .long 15
    .balign 8
    .short 0
    .short 0
    .long 8
multiboot2_header_end:

.section .text.boot,"ax"
.code32
.global _start
.type _start, @function
_start:
    cli
    cld
    cmpl $0x36d76289, %eax
    jne boot_halt
    movl $boot_stack_top, %esp
    andl $-16, %esp
    movl %eax, boot_magic
    movl %ebx, boot_info_ptr

    /* Identity-map the first 4 GiB using 2 MiB pages. */
    movl $page_directory_0, %edi
    xorl %eax, %eax
    movl $(4 * 1024), %ecx
    rep stosl

    movl $page_directory_0, %edi
    xorl %ecx, %ecx
1:
    movl %ecx, %eax
    shll $21, %eax
    orl $0x83, %eax
    movl %eax, (%edi,%ecx,8)
    movl $0, 4(%edi,%ecx,8)
    incl %ecx
    cmpl $(4 * 512), %ecx
    jne 1b

    movl $page_directory_0, %eax
    orl $0x3, %eax
    movl %eax, page_directory_pointer
    movl $0, page_directory_pointer+4
    movl $page_directory_1, %eax
    orl $0x3, %eax
    movl %eax, page_directory_pointer+8
    movl $0, page_directory_pointer+12
    movl $page_directory_2, %eax
    orl $0x3, %eax
    movl %eax, page_directory_pointer+16
    movl $0, page_directory_pointer+20
    movl $page_directory_3, %eax
    orl $0x3, %eax
    movl %eax, page_directory_pointer+24
    movl $0, page_directory_pointer+28

    movl $page_directory_pointer, %eax
    orl $0x3, %eax
    movl %eax, page_map_level4
    movl $0, page_map_level4+4
    movl $page_map_level4, %eax
    movl %eax, %cr3

    movl %cr4, %eax
    orl $(1 << 5), %eax
    movl %eax, %cr4
    movl $0xc0000080, %ecx
    rdmsr
    orl $(1 << 8), %eax
    pushl %eax
    pushl %edx
    movl $0x80000000, %eax
    cpuid
    cmpl $0x80000001, %eax
    jb .Lnx_restore
    movl $0x80000001, %eax
    cpuid
    testl $(1 << 20), %edx
    jz .Lnx_restore
    popl %edx
    popl %eax
    orl $(1 << 11), %eax
    jmp .Lnx_write
.Lnx_restore:
    popl %edx
    popl %eax
.Lnx_write:
    movl $0xc0000080, %ecx
    wrmsr
    movl %cr0, %eax
    orl $(1 << 31), %eax
    movl %eax, %cr0
    lgdt gdt_pointer
    ljmp $0x08, $long_mode_entry

.code64
long_mode_entry:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    xorw %ax, %ax
    movw %ax, %fs
    movw %ax, %gs
    leaq boot_stack_top(%rip), %rsp
    andq $-16, %rsp
    movl boot_magic(%rip), %edi
    movl boot_info_ptr(%rip), %esi
    call kernel_entry

boot_halt:
    cli
2:
    hlt
    jmp 2b

.balign 8
gdt:
    .quad 0
    .quad 0x00af9a000000ffff
    .quad 0x00cf92000000ffff
gdt_end:
gdt_pointer:
    .word gdt_end - gdt - 1
    .long gdt

.section .data
.balign 8
boot_magic: .long 0
boot_info_ptr: .long 0
.balign 4096
.global page_map_level4
page_map_level4: .skip 4096
page_directory_pointer: .skip 4096
page_directory_0: .skip 4096
page_directory_1: .skip 4096
page_directory_2: .skip 4096
page_directory_3: .skip 4096

.section .bss
.balign 16
boot_stack:
    .skip 65536
 .global boot_stack_top
boot_stack_top:
