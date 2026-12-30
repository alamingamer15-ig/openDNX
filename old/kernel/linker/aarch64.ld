OUTPUT_FORMAT("elf64-littleaarch64")
OUTPUT_ARCH(aarch64)
ENTRY(_start)
SECTIONS {
    . = 0x40080000;
    __image_start = .;
    .text : ALIGN(8) { KEEP(*(.text.boot)) *(.text .text.*) }
    .rodata : ALIGN(4096) { *(.rodata .rodata.*) }
    .data : ALIGN(4096) { *(.data .data.*) }
    .bss (NOLOAD) : ALIGN(4096) {
        __bss_start = .;
        *(COMMON)
        *(.bss .bss.*)
        __bss_end = .;
    }
    . = ALIGN(4096);
    __image_end = .;
    __image_size = __image_end - __image_start;
    /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment) }
}
