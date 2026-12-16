SECTIONS { . = 0x80000; .text : { *(.text.boot) *(.text*) } .rodata : { *(.rodata*) } .data : { *(.data*) } .bss : { *(.bss*) *(COMMON) } . = ALIGN(16); . += 0x20000; _stack = .; }
