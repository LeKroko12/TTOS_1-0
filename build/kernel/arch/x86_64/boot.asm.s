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
    and ax, 0xFFF3
    or  ax, 0x0002
    mov cr0, rax
    mov rax, cr4
    or  ax, (3 << 9)
    mov cr4, rax
    ret
.global arch_user_access_begin
.global arch_user_access_end
arch_user_access_begin:
    pushfq
    pop rax
    bts rax, 18
    push rax
    popfq
    ret
arch_user_access_end:
    pushfq
    pop rax
    btr rax, 18
    push rax
    popfq
    ret
