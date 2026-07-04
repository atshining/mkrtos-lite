/**
 * @file hello.c — XIP 内核模块示例
 *
 * 编译流程:
 *   1. 内核编译完 → gen_stubs.py 从 exportSym 生成 stub.S
 *   2. stub.S + hello.c 编译为 hello.elf
 *   3. module_pack.py → hello.mod → AppFS 打包
 *
 * 加载: insmod hello → mk_printk("...")
 * 卸载: rmmod hello
 */

#include <printk.h>

__attribute__((used)) static int hello_init(void)
{
    mk_printk("XIP module: hello_init\n");
    return 0;
}

__attribute__((used)) static void hello_exit(void)
{
    mk_printk("XIP module: hello_exit\n");
}
