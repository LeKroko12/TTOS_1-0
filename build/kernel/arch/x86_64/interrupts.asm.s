.intel_syntax noprefix
.code64

.section .text
.global gdt_load
.global tss_load
.global idt_load
.global isr_stub_table
.global isr_stub_128
.extern isr_dispatch
gdt_load:
    lgdt [rdi]
    mov ax, dx
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    push rsi
    lea rax, [rip + .L_gdt_load_reload_cs]
    push rax
    retfq
.L_gdt_load_reload_cs:
    ret
tss_load:
    ltr di
    ret
idt_load:
    lidt [rdi]
    ret
isr_common_stub:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    pushfq
    pop rax
    btr rax, 18
    push rax
    popfq
    cld
    mov rdi, rsp
    call isr_dispatch
    mov rsp, rax
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16
    iretq
isr_stub_0:
    push 0
    push 0
    jmp isr_common_stub
isr_stub_1:
    push 0
    push 1
    jmp isr_common_stub
isr_stub_2:
    push 0
    push 2
    jmp isr_common_stub
isr_stub_3:
    push 0
    push 3
    jmp isr_common_stub
isr_stub_4:
    push 0
    push 4
    jmp isr_common_stub
isr_stub_5:
    push 0
    push 5
    jmp isr_common_stub
isr_stub_6:
    push 0
    push 6
    jmp isr_common_stub
isr_stub_7:
    push 0
    push 7
    jmp isr_common_stub
isr_stub_8:
    push 8
    jmp isr_common_stub
isr_stub_9:
    push 0
    push 9
    jmp isr_common_stub
isr_stub_10:
    push 10
    jmp isr_common_stub
isr_stub_11:
    push 11
    jmp isr_common_stub
isr_stub_12:
    push 12
    jmp isr_common_stub
isr_stub_13:
    push 13
    jmp isr_common_stub
isr_stub_14:
    push 14
    jmp isr_common_stub
isr_stub_15:
    push 0
    push 15
    jmp isr_common_stub
isr_stub_16:
    push 0
    push 16
    jmp isr_common_stub
isr_stub_17:
    push 17
    jmp isr_common_stub
isr_stub_18:
    push 0
    push 18
    jmp isr_common_stub
isr_stub_19:
    push 0
    push 19
    jmp isr_common_stub
isr_stub_20:
    push 0
    push 20
    jmp isr_common_stub
isr_stub_21:
    push 21
    jmp isr_common_stub
isr_stub_22:
    push 0
    push 22
    jmp isr_common_stub
isr_stub_23:
    push 0
    push 23
    jmp isr_common_stub
isr_stub_24:
    push 0
    push 24
    jmp isr_common_stub
isr_stub_25:
    push 0
    push 25
    jmp isr_common_stub
isr_stub_26:
    push 0
    push 26
    jmp isr_common_stub
isr_stub_27:
    push 0
    push 27
    jmp isr_common_stub
isr_stub_28:
    push 0
    push 28
    jmp isr_common_stub
isr_stub_29:
    push 29
    jmp isr_common_stub
isr_stub_30:
    push 30
    jmp isr_common_stub
isr_stub_31:
    push 0
    push 31
    jmp isr_common_stub
isr_stub_32:
    push 0
    push 32
    jmp isr_common_stub
isr_stub_33:
    push 0
    push 33
    jmp isr_common_stub
isr_stub_34:
    push 0
    push 34
    jmp isr_common_stub
isr_stub_35:
    push 0
    push 35
    jmp isr_common_stub
isr_stub_36:
    push 0
    push 36
    jmp isr_common_stub
isr_stub_37:
    push 0
    push 37
    jmp isr_common_stub
isr_stub_38:
    push 0
    push 38
    jmp isr_common_stub
isr_stub_39:
    push 0
    push 39
    jmp isr_common_stub
isr_stub_40:
    push 0
    push 40
    jmp isr_common_stub
isr_stub_41:
    push 0
    push 41
    jmp isr_common_stub
isr_stub_42:
    push 0
    push 42
    jmp isr_common_stub
isr_stub_43:
    push 0
    push 43
    jmp isr_common_stub
isr_stub_44:
    push 0
    push 44
    jmp isr_common_stub
isr_stub_45:
    push 0
    push 45
    jmp isr_common_stub
isr_stub_46:
    push 0
    push 46
    jmp isr_common_stub
isr_stub_47:
    push 0
    push 47
    jmp isr_common_stub
isr_stub_128:
    push 0
    push 0x80
    jmp isr_common_stub
.section .rodata
    .balign 8
isr_stub_table:
    .quad isr_stub_0
    .quad isr_stub_1
    .quad isr_stub_2
    .quad isr_stub_3
    .quad isr_stub_4
    .quad isr_stub_5
    .quad isr_stub_6
    .quad isr_stub_7
    .quad isr_stub_8
    .quad isr_stub_9
    .quad isr_stub_10
    .quad isr_stub_11
    .quad isr_stub_12
    .quad isr_stub_13
    .quad isr_stub_14
    .quad isr_stub_15
    .quad isr_stub_16
    .quad isr_stub_17
    .quad isr_stub_18
    .quad isr_stub_19
    .quad isr_stub_20
    .quad isr_stub_21
    .quad isr_stub_22
    .quad isr_stub_23
    .quad isr_stub_24
    .quad isr_stub_25
    .quad isr_stub_26
    .quad isr_stub_27
    .quad isr_stub_28
    .quad isr_stub_29
    .quad isr_stub_30
    .quad isr_stub_31
    .quad isr_stub_32
    .quad isr_stub_33
    .quad isr_stub_34
    .quad isr_stub_35
    .quad isr_stub_36
    .quad isr_stub_37
    .quad isr_stub_38
    .quad isr_stub_39
    .quad isr_stub_40
    .quad isr_stub_41
    .quad isr_stub_42
    .quad isr_stub_43
    .quad isr_stub_44
    .quad isr_stub_45
    .quad isr_stub_46
    .quad isr_stub_47
