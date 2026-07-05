/**
 * @file gvar.c — 测试模块直接访问内核全局变量
 */
#include <printk.h>
#include <module.h>

__attribute__((used)) static int gvar_init(void)
{
    mk_printk("gvar: init, test_var=0x%x\n", mk_test_var);
    mk_test_var = 0xDEADBEEF;
    mk_printk("gvar: wrote 0xDEADBEEF, now=0x%x\n", mk_test_var);
    return 0;
}

__attribute__((used)) static void gvar_exit(void)
{
    mk_printk("gvar: exit, test_var=0x%x\n", mk_test_var);
}
