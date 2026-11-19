/* TTOS 1.0 Higher-Half x86_64 Kernel Linker Script */

OUTPUT_FORMAT(elf64-x86-64)
OUTPUT_ARCH(i386:x86-64)

ENTRY(kmain)

PHDRS
{
    limine_requests PT_LOAD FLAGS((1 << 1) | (1 << 2)); /* Read + Write */
    text            PT_LOAD FLAGS((1 << 0) | (1 << 2)); /* Execute + Read */
    rodata          PT_LOAD FLAGS((1 << 2));            /* Read only */
    data            PT_LOAD FLAGS((1 << 1) | (1 << 2)); /* Write + Read */
}

SECTIONS
{
    /* Higher-half kernel base address (-2 GiB) */
    . = 0xffffffff80000000;

    .limine_requests : {
        KEEP(*(.requests_start_marker))
        KEEP(*(.requests))
        KEEP(*(.requests_end_marker))
    } :limine_requests

    . = ALIGN(0x1000);

    .text : {
        *(.text .text.*)
    } :text

    . = ALIGN(0x1000);

    .rodata : {
        *(.rodata .rodata.*)
    } :rodata

    . = ALIGN(0x1000);

    .data : {
        *(.data .data.*)

        /* Static constructors/destructors are forbidden (spec §0.4.4, §2.2).
         * They are collected here only so the ASSERTs below can reject them. */
        __ttos_init_array_start = .;
        KEEP(*(.init_array .init_array.*))
        __ttos_init_array_end = .;
        __ttos_ctors_start = .;
        KEEP(*(.ctors .ctors.*))
        __ttos_ctors_end = .;
        __ttos_fini_array_start = .;
        KEEP(*(.fini_array .fini_array.* .dtors .dtors.*))
        __ttos_fini_array_end = .;
    } :data

    . = ALIGN(0x1000);

    .bss : {
        *(.bss .bss.*)
        *(COMMON)
    } :data

    /DISCARD/ : {
        *(.eh_frame*)
        *(.note .note.*)
        *(.comment)
    }
}

ASSERT(__ttos_init_array_end == __ttos_init_array_start,
       "TTOS: .init_array is not empty - global objects with constructors are forbidden (spec 0.4.4)")
ASSERT(__ttos_ctors_end == __ttos_ctors_start,
       "TTOS: .ctors is not empty - global objects with constructors are forbidden (spec 0.4.4)")
ASSERT(__ttos_fini_array_end == __ttos_fini_array_start,
       "TTOS: .fini_array is not empty - global destructors are forbidden (spec 0.4.4)")
