/* Two flat segments at the addresses CartOS uses. */
OUTPUT_ARCH(riscv)
ENTRY(_start)

MEMORY
{
    ro (rx) : ORIGIN = 0x10000000, LENGTH = 1M
    rw (rw) : ORIGIN = 0x20000000, LENGTH = 256K
}

SECTIONS
{
    .ro : { *(.text.init) *(.text .text.*) *(.rodata .rodata.* .srodata .srodata.*) } > ro
    .rw : {
        LONG(0) /* never empty, so objcopy always writes a file */
        . = 16K; /* stack */
        __stack_top = .;
        *(.data .data.* .sdata .sdata.*)
        . = ALIGN(4);
    } > rw
    /* The host clears everything past the image. */
    .bss (NOLOAD) : { *(.bss .bss.* .sbss .sbss.* COMMON) } > rw
    /DISCARD/ : { *(.comment) *(.riscv.attributes) *(.eh_frame*) *(.note*) }
}
