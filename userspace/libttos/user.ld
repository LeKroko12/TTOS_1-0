/* TTOS 1.0 - Userspace static ELF64 linker script (spec 10.2) */

OUTPUT_FORMAT(elf64-x86-64)
OUTPUT_ARCH(i386:x86-64)

ENTRY(_start)

PHDRS
{
    text   PT_LOAD FLAGS((1 << 2) | (1 << 0)); /* PF_R | PF_X */
    rodata PT_LOAD FLAGS((1 << 2));            /* PF_R        */
    data   PT_LOAD FLAGS((1 << 2) | (1 << 1)); /* PF_R | PF_W */
}

SECTIONS
{
    . = 0x0000000000400000;

    .text : {
        *(.text.startup .text.startup.*)
        *(.text .text.*)
    } :text

    . = ALIGN(0x1000);

    .rodata : {
        *(.rodata .rodata.*)
    } :rodata

    . = ALIGN(0x1000);

    .data : {
        *(.data .data.*)
    } :data

    .bss : {
        *(.bss .bss.*)
        *(COMMON)
    } :data

    /DISCARD/ : {
        *(.eh_frame*)
        *(.note .note.*)
        *(.comment)
        *(.interp)
        *(.dynamic)
    }
}
