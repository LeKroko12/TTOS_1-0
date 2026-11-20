/* TTOS 1.0 - libttos setjmp / longjmp for x86_64 SysV ABI (spec rev 4 §10.5)
 *
 * jmp_buf layout (8 x uint64_t):
 *   [0] rbx
 *   [1] rbp
 *   [2] r12
 *   [3] r13
 *   [4] r14
 *   [5] r15
 *   [6] rsp (caller's stack pointer after setjmp returns)
 *   [7] rip (return address)
 */

.intel_syntax noprefix

.section .text.setjmp, "ax", @progbits
.global setjmp
.type setjmp, @function
setjmp:
    mov [rdi +  0], rbx
    mov [rdi +  8], rbp
    mov [rdi + 16], r12
    mov [rdi + 24], r13
    mov [rdi + 32], r14
    mov [rdi + 40], r15
    lea rax, [rsp + 8]
    mov [rdi + 48], rax
    mov rax, [rsp]
    mov [rdi + 56], rax
    xor eax, eax
    ret

.section .text.longjmp, "ax", @progbits
.global longjmp
.type longjmp, @function
longjmp:
    mov eax, esi
    test eax, eax
    jnz 1f
    mov eax, 1
1:
    mov rbx, [rdi +  0]
    mov rbp, [rdi +  8]
    mov r12, [rdi + 16]
    mov r13, [rdi + 24]
    mov r14, [rdi + 32]
    mov r15, [rdi + 40]
    mov rsp, [rdi + 48]
    mov rdx, [rdi + 56]
    jmp rdx
