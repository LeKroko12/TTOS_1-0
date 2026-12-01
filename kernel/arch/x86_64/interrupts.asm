; TTOS 1.0 - x86_64 GDT, TSS, IDT, 48 ISR/IRQ stubs and the int 0x80 stub
;
; Stub contract (spec 4.2): push error code (0 or CPU), push vector,
; isr_common_stub saves rax..r15, calls isr_dispatch(frame) and resumes the
; frame returned in rax (frame swap = task switch). NASM subset only (spec 2.3).

[bits 64]

section .text

global gdt_load
global tss_load
global idt_load
global isr_stub_table
global isr_stub_128

extern isr_dispatch

; void gdt_load(const GdtDescriptor* gdtr, uint16_t code_sel, uint16_t data_sel)
; rdi = gdtr, rsi = code_sel, rdx = data_sel
gdt_load:
    lgdt [rdi]
    mov ax, dx
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    push rsi
    lea rax, [rel .reload_cs]
    push rax
    retfq
.reload_cs:
    ret

; void tss_load(uint16_t tss_sel)
tss_load:
    ltr di
    ret

; void idt_load(const IdtDescriptor* idtr)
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

    ; Clear RFLAGS.AC (SMAP override) on every kernel entry so ring 3 cannot
    ; carry a set AC flag into the kernel (spec rev 7 4.2, E15). Only the live
    ; RFLAGS is changed; the saved RFLAGS in the frame stays untouched and is
    ; restored by iretq. rax is already saved in the frame.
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

; CPU Exceptions (0..31)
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

; Hardware IRQs (32..47)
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

; System call gate (vector 0x80, DPL 3, interrupt gate)
isr_stub_128:
    push 0
    push 0x80
    jmp isr_common_stub

section .rodata
align 8
isr_stub_table:
    dq isr_stub_0
    dq isr_stub_1
    dq isr_stub_2
    dq isr_stub_3
    dq isr_stub_4
    dq isr_stub_5
    dq isr_stub_6
    dq isr_stub_7
    dq isr_stub_8
    dq isr_stub_9
    dq isr_stub_10
    dq isr_stub_11
    dq isr_stub_12
    dq isr_stub_13
    dq isr_stub_14
    dq isr_stub_15
    dq isr_stub_16
    dq isr_stub_17
    dq isr_stub_18
    dq isr_stub_19
    dq isr_stub_20
    dq isr_stub_21
    dq isr_stub_22
    dq isr_stub_23
    dq isr_stub_24
    dq isr_stub_25
    dq isr_stub_26
    dq isr_stub_27
    dq isr_stub_28
    dq isr_stub_29
    dq isr_stub_30
    dq isr_stub_31
    dq isr_stub_32
    dq isr_stub_33
    dq isr_stub_34
    dq isr_stub_35
    dq isr_stub_36
    dq isr_stub_37
    dq isr_stub_38
    dq isr_stub_39
    dq isr_stub_40
    dq isr_stub_41
    dq isr_stub_42
    dq isr_stub_43
    dq isr_stub_44
    dq isr_stub_45
    dq isr_stub_46
    dq isr_stub_47
