; TTOS 1.0 - x86_64 Low-Level CPU Helpers

[bits 64]

section .text

global arch_halt
global arch_pause
global arch_enable_sse

; Halts the CPU indefinitely with interrupts disabled.
arch_halt:
    cli
.halt_loop:
    hlt
    jmp .halt_loop

; Waits for the next hardware interrupt.
arch_pause:
    hlt
    ret

; Enables x87 FPU and SSE/SSE2 instructions in CR0 and CR4.
arch_enable_sse:
    mov rax, cr0
    and ax, 0xFFF3          ; Clear CR0.EM (bit 2) and CR0.TS (bit 3)
    or  ax, 0x0002          ; Set CR0.MP (bit 1)
    mov cr0, rax

    mov rax, cr4
    or  ax, (3 << 9)        ; Set CR4.OSFXSR (bit 9) and CR4.OSXMMEXCPT (bit 10)
    mov cr4, rax
    ret
