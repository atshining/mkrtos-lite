/**
 * @file signal.c
 * @brief POSIX 信号机制 — 内核实现
 *
 * 信号递送流程：
 * 1. signal_send() 设置 pending 位并唤醒不屏蔽此信号的线程
 * 2. 被唤醒/正常返回的线程在 syscall_entry() 安全点调用
 *    signal_deliver_pending()
 * 3. 信号递送：修改 PSP 硬件帧和 MSP entry_frame_t，重定向执行流
 * 4. 用户态 handler 返回 → sigreturn 蹦床 → sys_sigreturn 恢复上下文
 */

#include <util.h>

#if IS_ENABLED(CONFIG_SIGNAL)

#include <signal.h>
#include <task.h>
#include <thread.h>
#include <cpulock.h>
#include <arch.h>
#include <err.h>
#include <slist.h>
#include <string.h>
#include <wait.h>

/* ---- 默认动作判定 ---- */

/**
 * @brief 返回信号是否默认终止 task
 */
static int signal_is_fatal_default(int sig)
{
    switch (sig) {
    case SIGHUP:  /* SIGHUP */
    case SIGINT:  /* SIGINT */
    case SIGQUIT:  /* SIGQUIT */
    case SIGILL:  /* SIGILL */
    case SIGABRT:  /* SIGABRT */
    case SIGFPE:  /* SIGFPE */
    case SIGKILL:
    case SIGSEGV: /* SIGSEGV */
    case SIGBUS:  /* SIGBUS */
    case SIGPIPE: /* SIGPIPE */
    case SIGALRM: /* SIGALRM */
    case SIGTERM: /* SIGTERM */
    case SIGUSR1: /* SIGUSR1 */
    case SIGUSR2: /* SIGUSR2 */
    case SIGSYS: /* SIGSYS */
        return 1;
    default:
        return 0;
    }
}

/* ---- 公共 API ---- */

/**
 * @brief 向 task 发送信号，并唤醒不屏蔽此信号的线程
 */
int signal_send(mk_task_t *task, int sig)
{
    mk_thread_t *th;
    uint32_t sig_bit;

    if (!task || sig < 1 || sig >= 32)
        return -EINVAL;

    sig_bit = (1UL << sig);

    {
        mword_t s = mk_cpulock_lock();

        /* 设置 pending 位 */
        task->sig_pending |= sig_bit;

        /*
         * 找一个不屏蔽此信号的非空闲/死亡线程。
         * POSIX 语义：只需唤醒一个，唤醒后 break。
         */
        mk_slist_foreach(th, &task->thread_list, task_node)
        {
            if (th->sig_mask & sig_bit)
                continue;

            if (mk_thread_get_status(th) &
                (MK_THREAD_IDLE | MK_THREAD_DYING | MK_THREAD_DEAD))
                continue;

            mk_thread_signal_wakeup(th);
            break;
        }

        mk_cpulock_set(s);
    }

    return 0;
}

/* ---- 信号递送 ---- */

/**
 * @brief 计算并返回下一个待递送的信号号
 *
 * @return 信号号 (1-31)，0 表示无待递送信号
 */
static int signal_next_pending(mk_task_t *task, mk_thread_t *cur)
{
    uint32_t pending = task->sig_pending & ~cur->sig_mask;
    if (pending == 0)
        return 0;

    /* ffs 返回 1-indexed 最低置位 bit 位置。
     * 信号 N 存储在 bit N，故需减 1 得到信号号。 */
    return __builtin_ffs((int)pending) - 1;
}

/**
 * @brief 检查并递送当前线程的待处理信号
 *
 * 在 syscall_entry() 的安全点调用。
 * cpulock 保护整个递送流程，与 signal_send/sigaction 互斥。
 */
void signal_deliver_pending(mk_thread_t *cur, mk_task_t *task,
                            entry_frame_t *entry)
{
    int sig;
    void (*handler)(int);
    uint32_t psp;
    uint32_t *psp_hw;
    void (*restorer)(void);
    mword_t s;

    s = mk_cpulock_lock();

    sig = signal_next_pending(task, cur);
    if (sig == 0) {
        mk_cpulock_set(s);
        return;
    }

    handler = task->sig_handlers[sig];
    restorer = task->sig_restorer;

    /* ---- SIGKILL 无条件终止 ---- */
    if (sig == SIGKILL) {
        task->sig_pending &= ~(1U << sig);
        mk_cpulock_set(s);
        mk_task_kill(task);
        return;
    }

    /* ---- SIG_IGN: 清除 pending 并返回 ---- */
    if (handler == (void (*)(int))1) {
        task->sig_pending &= ~(1U << sig);
        mk_cpulock_set(s);
        return;
    }

    /* ---- SIG_DFL ---- */
    if (handler == NULL) {
        task->sig_pending &= ~(1U << sig);
        mk_cpulock_set(s);
        if (signal_is_fatal_default(sig))
            mk_task_kill(task);
        return;
    }

    /* ---- 用户自定义 handler: 验证 PSP 和 restorer ---- */
    psp = (uint32_t)arch_get_user_sp();

    /*
     * PSP 必须在当前线程的用户栈范围内：
     * - 主线程: usp_bottom .. usp_bottom+usp_size
     * - spawn 线程: task->mem.usp_ram .. +usp_ram_size
     * restorer 必须已设置。
     */
    if (restorer == NULL)
        goto fallback_dfl;

    if (psp == 0)
        goto fallback_dfl;

    if (cur->usp_bottom) {
        if (psp < (uint32_t)cur->usp_bottom ||
            psp >= (uint32_t)cur->usp_bottom + cur->usp_size)
            goto fallback_dfl;
    } else if (task->mem.usp_ram) {
        if (psp < (uint32_t)task->mem.usp_ram ||
            psp >= (uint32_t)task->mem.usp_ram + task->mem.usp_ram_size)
            goto fallback_dfl;
    } else {
        goto fallback_dfl;
    }

    psp_hw = (uint32_t *)psp;

    /*
     * 保存完整上下文到内核内存。
     *
     * entry_frame_t.ef_hard 中的 r12/lr/pc/xpsr 是内核构造的值
     * （r12=kernel_r12, lr=syscall_exit, pc=syscall_kernel_entry），
     * 而非用户原始值。用户原始值在 PSP 帧中。
     *
     * 保存 entry（含正确的用户 r4-r11 和 r0-r3），
     * 再用 PSP 帧中的用户值覆盖 ef_hard 的 r12/lr/pc/xpsr。
     */
    cur->saved_signal_ef = *entry;

    cur->saved_signal_ef.ef_hard.r12  = psp_hw[4];  /* 用户 r12 */
    cur->saved_signal_ef.ef_hard.lr   = psp_hw[5];  /* 用户 lr   */
    cur->saved_signal_ef.ef_hard.pc   = psp_hw[6];  /* 用户 pc   */
    cur->saved_signal_ef.ef_hard.xpsr = psp_hw[7];  /* 用户 xPSR */

    cur->saved_signal_psp = psp;
    cur->current_signal = sig;

    /* 清除 pending 位 */
    task->sig_pending &= ~(1U << sig);

    /* handler 执行期间屏蔽当前信号 */
    cur->sig_mask |= (1U << sig);

    /*
     * 修改用户 PSP 硬件帧：
     *   [0]=sig (r0), [1-4]=r1-r3/r12, [5]=restorer (lr),
     *   [6]=handler (pc), [7]=0x01000000 (xpsr, Thumb)
     */
    psp_hw[0] = (uint32_t)sig;
    psp_hw[1] = 0;
    psp_hw[2] = 0;
    psp_hw[3] = 0;
    psp_hw[4] = 0;
    psp_hw[5] = (uint32_t)restorer;
    psp_hw[6] = (uint32_t)handler;
    psp_hw[7] = 0x01000000;

    /*
     * 同步修改 MSP entry_frame_t 的 ef_hard。
     * syscall_ret_user 仅用 ef_hard.rg0[0] 写 PSP[0]，
     * 其余字段用于 sigreturn 上下文重建。
     */
    entry->ef_hard.rg0[0] = (uint32_t)sig;
    entry->ef_hard.rg0[1] = 0;
    entry->ef_hard.rg0[2] = 0;
    entry->ef_hard.rg0[3] = 0;
    entry->ef_hard.r12    = 0;
    entry->ef_hard.lr     = (umword_t)restorer;
    entry->ef_hard.pc     = (umword_t)handler;
    entry->ef_hard.xpsr   = 0x01000000;

    mk_cpulock_set(s);
    return;

fallback_dfl:
    task->sig_pending &= ~(1U << sig);
    mk_cpulock_set(s);
    if (signal_is_fatal_default(sig))
        mk_task_kill(task);
}

#endif /* CONFIG_SIGNAL */
