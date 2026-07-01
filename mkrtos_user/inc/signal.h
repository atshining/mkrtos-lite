/**
 * @file signal.h
 * @brief POSIX 信号 API — 用户态
 *
 * 提供 kill(), sigaction(), signal(), sigprocmask() 等标准 POSIX 信号接口。
 * 信号机制通过 CONFIG_SIGNAL Kconfig 选项控制。
 */

#pragma once

#include <sys/syscall_nr.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 信号号 ---- */
#define SIGHUP     1
#define SIGINT     2
#define SIGQUIT    3
#define SIGILL     4
#define SIGTRAP    5
#define SIGABRT    6
#define SIGBUS     7
#define SIGFPE     8
#define SIGKILL    9   /* 不可捕获/忽略 */
#define SIGUSR1   10
#define SIGSEGV   11
#define SIGUSR2   12
#define SIGPIPE   13
#define SIGALRM   14
#define SIGTERM   15
#define SIGSTKFLT 16
#define SIGCHLD   17
#define SIGCONT   18
#define SIGSTOP   19   /* 不可捕获/忽略 (嵌入式环境视为 no-op) */
#define SIGTSTP   20
#define SIGTTIN   21
#define SIGTTOU   22
#define SIGURG    23
#define SIGXCPU   24
#define SIGXFSZ   25
#define SIGVTALRM 26
#define SIGPROF   27
#define SIGWINCH  28
#define SIGIO     29
#define SIGPWR    30
#define SIGSYS    31
#define NSIG      32

/* ---- 特殊 handler 值 ---- */
#define SIG_DFL  ((void (*)(int))0)
#define SIG_IGN  ((void (*)(int))1)
#define SIG_ERR  ((void (*)(int))-1)

/* ---- sigprocmask how ---- */
#define SIG_BLOCK   0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

/* ---- sigaction flags ---- */
#define SA_NOCLDSTOP 1
#define SA_RESTART   2

/* ---- sigreturn 蹦床（用户态提供，供 sigaction 设置 sa_restorer）---- */
void __sigreturn_trampoline(void);

/* ---- 类型 ---- */
typedef void (*sighandler_t)(int);
typedef unsigned int sigset_t;

struct sigaction {
    void (*sa_handler)(int);
    int sa_flags;
    void (*sa_restorer)(void);
};

/* ---- 函数声明 ---- */

/**
 * @brief 向进程发送信号
 * @param pid 目标 PID (0 = 自身)
 * @param sig 信号号 (1-31)
 * @return 0 成功，-1 失败 (errno 设置)
 */
int kill(int pid, int sig);

/**
 * @brief 设置信号处理函数（简化接口）
 * @param sig     信号号
 * @param handler 处理函数 / SIG_DFL / SIG_IGN
 * @return 旧 handler，SIG_ERR 失败
 */
sighandler_t signal(int sig, sighandler_t handler);

/**
 * @brief 设置/获取信号处理动作
 * @param sig  信号号
 * @param act  新动作（可为 NULL）
 * @param oact 旧动作输出（可为 NULL）
 * @return 0 成功，-1 失败
 */
int sigaction(int sig, const struct sigaction *act, struct sigaction *oact);

/**
 * @brief 操作线程信号屏蔽字
 * @param how  SIG_BLOCK / SIG_UNBLOCK / SIG_SETMASK
 * @param set  新屏蔽字（可为 NULL）
 * @param oset 旧屏蔽字输出（可为 NULL）
 * @return 0 成功，-1 失败
 */
int sigprocmask(int how, const sigset_t *set, sigset_t *oset);

/**
 * @brief 清空信号集
 */
int sigemptyset(sigset_t *set);

/**
 * @brief 填满信号集
 */
int sigfillset(sigset_t *set);

/**
 * @brief 向信号集添加信号
 */
int sigaddset(sigset_t *set, int sig);

/**
 * @brief 从信号集删除信号
 */
int sigdelset(sigset_t *set, int sig);

/**
 * @brief 测试信号是否在信号集中
 * @return 1 在集合中，0 不在，-1 无效信号
 */
int sigismember(const sigset_t *set, int sig);

#ifdef __cplusplus
}
#endif
