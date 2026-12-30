/* Common x86_64 exception and hardware IRQ entry points. */
.section .text
.code64
.extern exception_dispatch
.extern irq_dispatch

.macro ISR_NOERR number
.global isr_\number
.type isr_\number, @function
isr_\number:
    pushq $0
    pushq $\number
    jmp isr_common
.endm

.macro ISR_ERR number
.global isr_\number
.type isr_\number, @function
isr_\number:
    pushq $\number
    jmp isr_common
.endm

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

.macro IRQ_STUB number
.global irq_\number
.type irq_\number, @function
irq_\number:
    pushq $0
    pushq $(32 + \number)
    jmp irq_common
.endm

IRQ_STUB 0
IRQ_STUB 1
IRQ_STUB 2
IRQ_STUB 3
IRQ_STUB 4
IRQ_STUB 5
IRQ_STUB 6
IRQ_STUB 7
IRQ_STUB 8
IRQ_STUB 9
IRQ_STUB 10
IRQ_STUB 11
IRQ_STUB 12
IRQ_STUB 13
IRQ_STUB 14
IRQ_STUB 15

.global isr_default
.type isr_default, @function
isr_default:
    pushq $0
    pushq $48
    jmp isr_common

.global isr_tlb_shootdown
.type isr_tlb_shootdown, @function
isr_tlb_shootdown:
    pushq $0
    pushq $240
    jmp irq_common

.global isr_reschedule
.type isr_reschedule, @function
isr_reschedule:
    pushq $0
    pushq $241
    jmp irq_common

.global isr_spurious
.type isr_spurious, @function
isr_spurious:
    iretq

.macro SAVE_REGISTERS
    cld
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rbp
    pushq %rdi
    pushq %rsi
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
.endm

.macro RESTORE_REGISTERS
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rsi
    popq %rdi
    popq %rbp
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    addq $16, %rsp
    iretq
.endm

isr_common:
    SAVE_REGISTERS
    movq %rsp, %rdi
    movq %rsp, %r12
    andq $-16, %rsp
    call exception_dispatch
    movq %r12, %rsp
    RESTORE_REGISTERS

irq_common:
    SAVE_REGISTERS
    movq %rsp, %rdi
    movq %rsp, %r12
    andq $-16, %rsp
    call irq_dispatch
    movq %r12, %rsp
    RESTORE_REGISTERS

.section .rodata
.balign 8
.global isr_stub_table
isr_stub_table:
    .quad isr_0, isr_1, isr_2, isr_3
    .quad isr_4, isr_5, isr_6, isr_7
    .quad isr_8, isr_9, isr_10, isr_11
    .quad isr_12, isr_13, isr_14, isr_15
    .quad isr_16, isr_17, isr_18, isr_19
    .quad isr_20, isr_21, isr_22, isr_23
    .quad isr_24, isr_25, isr_26, isr_27
    .quad isr_28, isr_29, isr_30, isr_31
    .quad irq_0, irq_1, irq_2, irq_3
    .quad irq_4, irq_5, irq_6, irq_7
    .quad irq_8, irq_9, irq_10, irq_11
    .quad irq_12, irq_13, irq_14, irq_15
