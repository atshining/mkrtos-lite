MEMORY
{
  FLASH (rx): ORIGIN = 0x8000000 + 0x1000, LENGTH = 0x3000
  RAM (xrw): ORIGIN = 0x20000000, LENGTH = 0x80000 - 0x1000
}
ENTRY(Reset_Handler)
SECTIONS {
  .isr_vector : { KEEP(*(.isr_vector)) } > FLASH
  .text : { *(.text*) } > FLASH
  .rodata : { *(.rodata*) } > FLASH
  .data : { _sdata = .; *(.data*) ; _edata = .; } > RAM AT> FLASH
  .bss : { _sbss = .; *(.bss*) ; _ebss = .; } > RAM
  _estack = ORIGIN(RAM) + LENGTH(RAM);
  _sidata = LOADADDR(.data);
}
