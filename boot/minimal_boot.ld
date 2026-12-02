/* Boot 独立链接 App 安装器，擦写时从 AXI SRAM 执行。 */
ENTRY(Boot_Reset_Handler)
MEMORY {
    FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 128K
    AXI (rwx) : ORIGIN = 0x24000000, LENGTH = 512K
    RAM (rw) : ORIGIN = 0x20000000, LENGTH = 128K
}
SECTIONS {
    .isr_vector : { KEEP(*(.isr_vector)) } >FLASH
    .text : { *(.text*) *(.rodata*) *(.ARM.extab*) } >FLASH
    .ARM.exidx : { __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; } >FLASH
    .ramfunc : { . = ALIGN(4); _sramfn = .; *(.ramfunc*) . = ALIGN(4); _eramfn = .; } >AXI AT>FLASH
    _siramfn = LOADADDR(.ramfunc);
    .data : { . = ALIGN(4); _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } >RAM AT>FLASH
    _sidata = LOADADDR(.data);
    ASSERT(LOADADDR(.data) + SIZEOF(.data) <= 0x0801FF80, "Boot 不得覆盖签名出厂清单")
    .bss (NOLOAD) : { . = ALIGN(8); _sbss = .; *(.bss*) *(COMMON) . = ALIGN(8); _ebss = .; } >RAM
    ASSERT(_ebss <= 0x2001C000, "Boot必须保留至少16KiB栈")
    /DISCARD/ : { *(.comment) *(.note*) }
}
