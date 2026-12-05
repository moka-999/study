/* QEMU MPS2-AN500 memory layout for the offline B1 fixtures. */
ENTRY(test_reset)
MEMORY {
    ROM (rx) : ORIGIN = 0x00000000, LENGTH = 128K
    RAM (rw) : ORIGIN = 0x20000000, LENGTH = 4M
}
SECTIONS {
    .isr_vector : { KEEP(*(.isr_vector)) } >ROM
    .text : { *(.text*) *(.rodata*) *(.ARM.extab*) } >ROM
    .ARM.exidx : { __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; } >ROM
    .data : { . = ALIGN(4); _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } >RAM AT>ROM
    _sidata = LOADADDR(.data);
    .bss (NOLOAD) : {
        . = ALIGN(8); _sbss = .;
        *(.bss*) *(COMMON)
        . = ALIGN(8); _ebss = .;
    } >RAM
    PROVIDE(end = _ebss);
    ASSERT(_ebss < 0x203FC000, "Leave 16KiB test stack")
}
