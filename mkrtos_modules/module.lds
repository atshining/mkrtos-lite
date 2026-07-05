/*
 * module.lds — XIP 内核模块链接脚本
 *
 * Flash: .text (代码 + stub) + .rodata → 只读 XIP
 * RAM:   .got (导入表) + .data + .bss → 加载时分配
 *
 * R9 寄存器由加载器设置为 RAM base (GOT 起始)。
 * stub 通过 R9 + offset 从 GOT 加载内核函数地址后跳转。
 */

SECTIONS
{
    . = 0;

    __text_start__ = .;

    .text : {
        *(.text.stubs .text.stubs.*)   /* stubs (each in own section for --gc-section) */
        *(.text) *(.text.*)
        *(.rodata) *(.rodata.*)
        . = ALIGN(4);
        __rel_start__ = .;
        *(.rel.data .rel.data.*)
        __rel_end__ = .;
    }

    __data_start__ = .;

    .data : {
        . = ALIGN(4);
        /* import first (R9+0, stub offset 0), GOT follows */
        __import_start__ = .;
        . += (256 * 4);
        __got_start__ = .;
        *(.got)
        *(.got.plt)
        __got_end__ = .;
        *(.data) *(.data.*)
        __data_end__ = .;
    }

    .bss (NOLOAD) : {
        __bss_start__ = .;
        *(.bss) *(.bss.*)
        __bss_end__ = .;
    }

    __ram_size__ = SIZEOF(.data) + SIZEOF(.bss);
}
