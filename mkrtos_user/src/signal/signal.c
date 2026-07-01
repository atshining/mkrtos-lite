/**
 * @file signal.c
 * @brief POSIX 信号 API — 用户态实现
 *
 * 封装对应的内核系统调用，提供标准 POSIX 接口。
 * 信号机制通过 CONFIG_SIGNAL Kconfig 选项控制；
 * 若未开启，这些函数将返回 -ENOSYS。
 */

#include <signal.h>
#include <syscall.h>
#include <errno.h>

/*
 * 仅当内核开启 CONFIG_SIGNAL 时编译。
 * 条件编译依赖 autoconf.h（通过 -include 全局注入）。
 */
#ifdef CONFIG_SIGNAL

/* ---- sigreturn 蹦床 ---- */

/**
 * @brief 信号 handler 返回时自动跳转至此，执行 sigreturn 系统调用
 *
 * 此函数在信号递送时被内核设置为 handler 的 LR，
 * handler 执行 bx lr 后进入此函数，触发 sigreturn syscall
 * 恢复被信号中断前的完整上下文。
 *
 * 使用 naked 属性避免编译器生成 prologue/epilogue 破坏寄存器状态。
 */
__attribute__((naked)) void __sigreturn_trampoline(void)
{
    __asm__ __volatile__(
        "mov r5, %[nr]\n"
        "svc #128\n"
        "b .\n"
        :
        : [nr] "i" (SYSCALL_SIGRETURN)
        : "memory"
    );
}

/* ---- kill ---- */

int kill(int pid, int sig)
{
    long r = __syscall(SYS_kill, (long)pid, (long)sig, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/* ---- signal (简化接口) ---- */

sighandler_t signal(int sig, sighandler_t handler)
{
    struct sigaction act, oact;

    act.sa_handler = handler;
    act.sa_flags = 0;
    act.sa_restorer = __sigreturn_trampoline;

    if (sigaction(sig, &act, &oact) < 0)
        return SIG_ERR;

    return oact.sa_handler;
}

/* ---- sigaction ---- */

int sigaction(int sig, const struct sigaction *act, struct sigaction *oact)
{
    long r = __syscall(SYS_sigaction,
                       (long)sig,
                       (long)act,
                       (long)oact);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/* ---- sigprocmask ---- */

int sigprocmask(int how, const sigset_t *set, sigset_t *oset)
{
    long set_val = set ? (long)(*set) : 0;
    long r = __syscall(SYS_sigprocmask,
                       (long)how,
                       set_val,
                       (long)oset);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/* ---- sigset 操作 ---- */

int sigemptyset(sigset_t *set)
{
    if (!set) { errno = EINVAL; return -1; }
    *set = 0;
    return 0;
}

int sigfillset(sigset_t *set)
{
    if (!set) { errno = EINVAL; return -1; }
    /* 所有标准信号 (1-31)，排除 SIGKILL 和 SIGSTOP (不可屏蔽) */
    *set = 0xFFFFFFFF & ~((1U << 9) | (1U << 19));
    return 0;
}

int sigaddset(sigset_t *set, int sig)
{
    if (!set || sig < 1 || sig >= NSIG) { errno = EINVAL; return -1; }
    *set |= (1U << sig);
    return 0;
}

int sigdelset(sigset_t *set, int sig)
{
    if (!set || sig < 1 || sig >= NSIG) { errno = EINVAL; return -1; }
    *set &= ~(1U << sig);
    return 0;
}

int sigismember(const sigset_t *set, int sig)
{
    if (!set || sig < 1 || sig >= NSIG) { errno = EINVAL; return -1; }
    return (*set & (1U << sig)) ? 1 : 0;
}

#endif /* CONFIG_SIGNAL */
