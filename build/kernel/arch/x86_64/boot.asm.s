.intel_syntax noprefix
.code64

.section .text
.global arch_halt
.global arch_pause
.global arch_enable_sse
arch_halt:
    cli
.L_arch_halt_halt_loop:
    hlt
    jmp .L_arch_halt_halt_loop
arch_pause:
    hlt
    ret
arch_enable_sse:
    mov rax, cr0
    and ax, 0xFFFB
    or  ax, 0x0002
    mov cr0, rax
    mov rax, cr4
    or  ax, (3 << 9)
    mov cr4, rax
    ret
