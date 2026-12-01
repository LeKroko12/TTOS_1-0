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

; ---------------------------------------------------------------------------
; SMAP user-access windows (spec rev 7 §4.3 E15, §4.5).
; RFLAGS.AC (bit 18) is changed through pushfq/popfq instead of stac/clac, so
; both helpers also run on CPUs without SMAP (no #UD; AC has no alignment
; effect in ring 0). Only kernel/syscall/usercopy.cpp opens windows.
; Clobbers rax only (caller-saved in the SysV ABI).
; ---------------------------------------------------------------------------
global arch_user_access_begin
global arch_user_access_end

; Sets RFLAGS.AC: supervisor accesses to user pages are allowed.
arch_user_access_begin:
    pushfq
    pop rax
    bts rax, 18
    push rax
    popfq
    ret

; Clears RFLAGS.AC: SMAP protection is active again.
arch_user_access_end:
    pushfq
    pop rax
    btr rax, 18
    push rax
    popfq
    ret
