/* Switch kernel stacks while preserving the SysV AMD64 callee-saved set.
 * rdi = saved RSP slot for the outgoing task; rsi = incoming task RSP.
 */
.section .text
.code64
.extern scheduler_switch_complete
.global dnl_x86_64_context_switch
.type dnl_x86_64_context_switch, @function
dnl_x86_64_context_switch:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    /* Clear the outgoing-stack guard only after execution is on the new stack. */
    movq %rsp, %r12
    andq $-16, %rsp
    call scheduler_switch_complete
    movq %r12, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret
.size dnl_x86_64_context_switch, .-dnl_x86_64_context_switch
