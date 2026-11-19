/* TTOS 1.0 - Userspace crt0 entry point (spec 10.1) */

.intel_syntax noprefix
.section .text.startup, "ax", @progbits
.global _start
.extern main
.extern ttos_exit

_start:
    /* Kernel enters with rdi = argc, rsi = argv, rsp 16-byte aligned. */
    xor rbp, rbp
    call main
    movsxd rdi, eax
    call ttos_exit
1:
    jmp 1b
