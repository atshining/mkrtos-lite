/* GD32F527ZST7 bootstrap linker script */
MEMORY
{
  FLASH (rx): ORIGIN = CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSEL_TEXT_SIZE, LENGTH = CONFIG_BOOTSTRAP_TEXT_SIZE
  RAM (xrw): ORIGIN = CONFIG_SYS_DATA_ADDR, LENGTH = CONFIG_SYS_DATA_SIZE - 0x1000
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
