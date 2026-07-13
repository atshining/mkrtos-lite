/* Entry Point */
ENTRY(Reset_Handler)

/* Specify the memory areas */
MEMORY
{
  RAM (arw)      : ORIGIN = CONFIG_SYS_DATA_ADDR, LENGTH = CONFIG_SYS_DATA_SIZE
  FLASH (arx)    : ORIGIN = CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE * 2 + CONFIG_CFG_TEXT_SIZE * 2, LENGTH = CONFIG_KNL_TEXT_SIZE
#ifdef CONFIG_PSRAM
  PSRAM (arw)    : ORIGIN = CONFIG_PSRAM_BASE_ADDR, LENGTH = CONFIG_PSRAM_SIZE
#endif
}

/* Define output sections */
SECTIONS
{
  . = ORIGIN(FLASH);
  _stext = .;        /* define a global symbol at start of code */
  .text :
  {
      KEEP(*(.isr_vector))

      *(.text)
      *(.text*)
      *(.rodata*)
  } > FLASH

  /* The program code and other data goes into FLASH */
  .text :
  {
    . = ALIGN(4);
    *(.text)           /* .text sections (code) */
    *(.text*)          /* .text* sections (code) */
    *(.glue_7)         /* glue arm to thumb code */
    *(.glue_7t)        /* glue thumb to arm code */
    *(.eh_frame)

    KEEP (*(.init))
    KEEP (*(.fini))

    . = ALIGN(4);
    _etext = .;        /* define a global symbols at end of code */

  } >FLASH

#ifdef CONFIG_PSRAM
  /* PSRAM 代码段 — 关键性能路径可放入此段 (通过 section.h 的 PSRAM_CODE 属性) */
  .psram.text :
  {
    . = ALIGN(4);
    __psram_text_start = .;
    *(.psram.text*)
    . = ALIGN(4);
    __psram_text_end = .;
  } >PSRAM AT> FLASH
  __psram_text_load = LOADADDR(.psram.text);
  __psram_text_size = SIZEOF(.psram.text);
#endif /* CONFIG_PSRAM */

  /* Constant data goes into FLASH */
  .rodata :
  {
    . = ALIGN(4);
    *(.rodata)         /* .rodata sections (constants, strings, etc.) */
    *(.rodata*)        /* .rodata* sections (constants, strings, etc.) */

    /* Letter Shell 命令段 */
    . = ALIGN(4);
    _shell_command_start = .;
    KEEP(*(shellCommand))
    _shell_command_end = .;

    /* 内核符号导出表 */
    . = ALIGN(4);
    _export_sym_start = .;
    KEEP(*(exportSym))
    _export_sym_end = .;

    . = ALIGN(4);
  } >FLASH

  .ARM.extab   : { *(.ARM.extab* .gnu.linkonce.armextab.*) } >FLASH
  .ARM : {
    __exidx_start = .;
    *(.ARM.exidx*)
    __exidx_end = .;
  } >FLASH

  .preinit_array     :
  {
    PROVIDE_HIDDEN (__preinit_array_start = .);
    KEEP (*(.preinit_array*))
    PROVIDE_HIDDEN (__preinit_array_end = .);
  } >FLASH
  .init_array :
  {
    PROVIDE_HIDDEN (__init_array_start = .);
    KEEP (*(SORT(.init_array.*)))
    KEEP (*(.init_array*))
    PROVIDE_HIDDEN (__init_array_end = .);
  } >FLASH
  .fini_array :
  {
    PROVIDE_HIDDEN (__fini_array_start = .);
    KEEP (*(SORT(.fini_array.*)))
    KEEP (*(.fini_array*))
    PROVIDE_HIDDEN (__fini_array_end = .);
  } >FLASH

  /* used by the startup to initialize data */
  _sidata = LOADADDR(.data);

  /* Initialized data sections goes into RAM, load LMA copy after code */
  .data :
  {
    . = ALIGN(4);
    _sdata = .;        /* create a global symbol at data start */
    *(.data)           /* .data sections */
    *(.data*)          /* .data* sections */
#ifdef CONFIG_PSRAM
    LONG (LOADADDR(.psram.data))                                /* Source address */
    LONG (__psram_data_start)                                 /* Destination address */
    LONG ((__psram_data_end - __psram_data_start) / 4)      /* Size in words */
#endif /* CONFIG_PSRAM */
    . = ALIGN(32);
    KEEP(*(.sram.text))                               /* SRAM code */
    KEEP(*(.sram.text.*))
    . = ALIGN(0x4);
    _pre_cpu_data_start = .;
    KEEP (*(.data.per_cpu))
    _pre_cpu_data_end = .;

    . = ALIGN(4);
    _edata = .;        /* define a global symbol at data end */
  } >RAM AT> FLASH

#ifdef CONFIG_PSRAM
  /* PSRAM 初始化数据 — 加载地址在 FLASH, 运行时复制到 PSRAM */
  .psram.data :
  {
    . = ALIGN(64);     /* Cache line 对齐 */
    __psram_data_start = .;
    *(.psram.data*)
    . = ALIGN(64);
    __psram_data_end = .;
  } >PSRAM AT> FLASH
  __psram_data_load = LOADADDR(.psram.data);
  __psram_data_size = SIZEOF(.psram.data);
#endif /* CONFIG_PSRAM */

  /* Uninitialized data section */
  . = ALIGN(4);
  .bss :
  {
    /* This is used by the startup in order to initialize the .bss secion */
    _sbss = .;         /* define a global symbol at bss start */
    __bss_start__ = _sbss;
    *(.bss)
    *(.bss*)
    *(COMMON)

    . = ALIGN(4);
    _ebss = .;         /* define a global symbol at bss end */
    __bss_end__ = _ebss;
  } >RAM

#ifdef CONFIG_PSRAM
  /* PSRAM 未初始化数据 (BSS) — NOLOAD, 启动时由 psram_data_init() 清空 */
  .psram.bss (NOLOAD) :
  {
    . = ALIGN(64);
    __psram_bss_start = .;
    *(.psram.bss*)
    . = ALIGN(64);
    __psram_bss_end = .;
  } >PSRAM

  /*
   * PSRAM 堆 — 供 kmem_alloc 使用。
   * 不创建 section (避免 BSS segment 膨胀 16MB)，仅导出起止符号。
   * 堆范围: .psram.bss 结束 → PSRAM 末端
   */
  __psram_heap_start = ALIGN(__psram_bss_end, 64);
  __psram_heap_end   = ORIGIN(PSRAM) + LENGTH(PSRAM);

  /* PSRAM 导出符号 (供应用层查询) */
  __psram_base   = ORIGIN(PSRAM);
  __psram_size   = LENGTH(PSRAM);
#endif /* CONFIG_PSRAM */

  .ARM.attributes 0 : { *(.ARM.attributes) }
}
