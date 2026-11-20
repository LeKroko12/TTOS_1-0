/* TTOS 1.0 - Userspace crt0 entry point (spec rev 4 §10.1) */

.intel_syntax noprefix
.section .text.startup, "ax", @progbits
.global _start
.extern main
.extern exit

_start:
    /* Kernel enters with rdi = argc, rsi = argv, rsp 16-byte aligned.
     * The call instruction pushes an 8-byte return address, giving
     * rsp == 8 (mod 16) at main() entry as required by the SysV ABI. */
    xor rbp, rbp
    call main
    mov edi, eax
    call exit
1:
    jmp 1b
