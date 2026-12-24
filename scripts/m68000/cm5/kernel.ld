/* SPDX-License-Identifier: MIT */
ENTRY(_start)
PHDRS {
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}
SECTIONS {
    . = 0x80000;
    .text : { KEEP(*(.boot)) *(.text .text.*) } :text
    .rodata : { *(.rodata .rodata.*) } :text
    .eh_frame : ALIGN(8) { __eh_begin = .; KEEP(*(.eh_frame)) LONG(0) } :text
    .gcc_except_table : { *(.gcc_except_table*) } :text
    . = ALIGN(4096);
    .data : { *(.data .data.* .sdata* .got*) } :data
    .init_array : ALIGN(8) {
        __init_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*))) KEEP(*(.init_array))
        __init_array_end = .;
    } :data
    .bss (NOLOAD) : ALIGN(4096) {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(16);
        __bss_end = .;
    } :data
    . = ALIGN(64);
    end = .;
    ASSERT(end < 0x4000000, "stock image exceeds static allocation")
    /DISCARD/ : { *(.comment .note.*) }
}
