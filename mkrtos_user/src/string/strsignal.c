/**
 * @file strsignal.c
 * @brief strsignal — 返回信号编号的描述字符串 (简化版)
 *
 * 嵌入式环境只定义常用信号.
 * 完整版来自 musl, 需引入 POSIX 信号全集和 locale 支持.
 */

#include <string.h>
#include <signal.h>

static const char *const sigmap[] = {
    [SIGINT]  = "Interrupt",
    [SIGILL]  = "Illegal instruction",
    [SIGABRT] = "Aborted",
    [SIGFPE]  = "Floating point exception",
    [SIGKILL] = "Killed",
    [SIGSEGV] = "Segmentation fault",
    [SIGTERM] = "Terminated",
    [SIGSTOP] = "Stopped",
};

char *strsignal(int signum)
{
    if ((unsigned)signum >= sizeof(sigmap)/sizeof(sigmap[0]) || !sigmap[signum])
        return "Unknown signal";
    return (char *)sigmap[signum];
}
