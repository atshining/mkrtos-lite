/**
 * @file assert.c
 * @brief __assert_fail — 断言失败处理 (移植自 musl，适配嵌入式环境)
 *
 * 嵌入式环境中 printf 输出到串口，abort() 替换为死循环 (方便调试)。
 */

#include <stdio.h>
#include <thread.h>

_Noreturn void __assert_fail(const char *expr, const char *file, int line, const char *func)
{
	printf("Assertion failed: %s (%s: %s: %d)\n", expr, file, func, line);
	thread_exit(); /* TODO:退出当前进程 */
	for (;;) { }
}
