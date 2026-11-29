/* TTOS 1.0 - QuickJS port: run a function on a private stack (spec rev 5 §7.9.5).
 *
 * int qjs_call_on_stack(void* stack_top, int (*fn)(void* arg), void* arg);
 *
 *   rdi = stack_top (highest address of the new stack, aligned down to 16 here)
 *   rsi = fn, rdx = arg
 *
 * The old stack pointer is kept in rbp (callee-saved, so fn preserves it).
 * At the `call` the new rsp is 16-byte aligned, so fn starts with
 * rsp == 8 (mod 16) as required by the SysV ABI. fn's int result stays in eax.
 */

    .text
    .globl  qjs_call_on_stack
    .type   qjs_call_on_stack, @function
    .p2align 4
qjs_call_on_stack:
    .cfi_startproc
    pushq   %rbp
    .cfi_def_cfa_offset 16
    .cfi_offset %rbp, -16
    movq    %rsp, %rbp
    .cfi_def_cfa_register %rbp
    andq    $-16, %rdi
    movq    %rdi, %rsp
    movq    %rsi, %rax
    movq    %rdx, %rdi
    callq   *%rax
    movq    %rbp, %rsp
    popq    %rbp
    .cfi_def_cfa %rsp, 8
    retq
    .cfi_endproc
    .size   qjs_call_on_stack, . - qjs_call_on_stack

    .section .note.GNU-stack, "", @progbits
