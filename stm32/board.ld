ENTRY(reset)
MEMORY {
  FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 28K
  RAM (rwx) : ORIGIN = 0x20000000, LENGTH = 8K
}
SECTIONS {
  .vectors : { KEEP(*(.vectors)) } > FLASH
  .text : { *(.text*) *(.rodata*) . = ALIGN(4); } > FLASH
  .data : { _data = .; *(.data*) . = ALIGN(4); _edata = .; } > RAM AT> FLASH
  _load = LOADADDR(.data);
  .bss (NOLOAD) : { _bss = .; *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; } > RAM
  _stack = ORIGIN(RAM) + LENGTH(RAM);
  ASSERT(_ebss <= _stack - 2048, "insufficient stack")
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) }
}
