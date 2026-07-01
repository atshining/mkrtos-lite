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
    case 1:  /* SIGHUP */
    case 2:  /* SIGINT */
    case 3:  /* SIGQUIT */
    case 4:  /* SIGILL */
    case 6:  /* SIGABRT */
    case 8:  /* SIGFPE */
    case 9:  /* SIGKILL */
    case 11: /* SIGSEGV */
    case 7:  /* SIGBUS */
    case 13: /* SIGPIPE */
    case 14: /* SIGALRM */
    case 15: /* SIGTERM */
    case 10: /* SIGUSR1 */
    case 12: /* SIGUSR2 */
    case 31: /* SIGSYS */
        return 1;
    default:
        return 0;
    }
}

/* ---- 公共 API ---- */

/**
 * @brief 向 task 发送信号，并唤醒不屏蔽此信号的线程
 *
 * 设置 sig_pending 位，遍历 task 的线程列表，对每个
 * 不屏蔽此信号的非空闲/非死亡线程调用 mk_thread_signal_wakeup()。
 *
 * @param task 目标 task
 * @param sig  信号号 (1-31)
 * @return 0 成功，-EINVAL 无效参数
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
         *
         * POSIX 语义：信号递送给进程中恰好一个线程。
         * 只需唤醒一个线程即可，无需遍历全部。
         *
         * 优先选择阻塞中的线程（SUSPEND），使其立即返回
         * 并在 syscall_entry 安全点递送信号。
         * 若无阻塞线程（全部在运行），仅设置 pending 位，
         * 信号将在任一线程下次 syscall 返回时自然递送。
         */
        mk_slist_foreach(th, &task->thread_list, kobj.task_node)
        {
            if (th->sig_mask & sig_bit)
                continue;

            if (mk_thread_get_status(th) &
                (MK_THREAD_IDLE | MK_THREAD_DYING | MK_THREAD_DEAD))
                continue;

            /* 找到第一个候选线程：尝试唤醒（若在运行则为 no-op），然后停止 */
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
     * 信号 N 存储在 bit N，故需减 1 得到信号号。
     * 例: signal 17 (SIGCHLD) → bit 17 → ffs 返回 18 → 18-1=17。 */
    return __builtin_ffs((int)pending) - 1;
}

/**
 * @brief 检查并递送当前线程的待处理信号
 *
 * 在 syscall_entry() 的安全点调用。
 * 不在信号 handler 中嵌套递送（避免栈帧管理复杂度）。
 */
void signal_deliver_pending(mk_thread_t *cur, mk_task_t *task,
                            entry_frame_t *entry)
{
    int sig = signal_next_pending(task, cur);
    if (sig == 0)
        return;

    void (*handler)(int) = task->sig_handlers[sig];

    /* ---- SIGKILL 无条件终止 ---- */
    if (sig == 9) {
        task->sig_pending &= ~(1UL << sig);
        mk_task_kill(task);
        return;
    }

    /* ---- SIG_IGN: 清除 pending 并返回 ---- */
    if (handler == (void (*)(int))1) {
        task->sig_pending &= ~(1UL << sig);
        return;
    }

    /* ---- SIG_DFL ---- */
    if (handler == NULL) {
        task->sig_pending &= ~(1UL << sig);
        if (signal_is_fatal_default(sig)) {
            mk_task_kill(task);
        }
        /* 非致命默认动作：已清除 pending，忽略 */
        return;
    }

    /* ---- 用户自定义 handler ---- */
    {
        uint32_t psp;
        uint32_t *psp_hw;

        /* 读取用户 PSP */
        psp = (uint32_t)arch_get_user_sp();

        /*
         * 安全检查：PSP 为 0 表示当前是内核线程（无用户栈），
         * 或 restorer 未设置，此时无法安全递送用户态 handler。
         * 回退为 SIG_DFL 处理。
         *
         * 同时检查 PSP 是否在合法用户 RAM 范围内
         * （0x20000000 ~ 0x20000000+CONFIG_SYS_DATA_SIZE），
         * 防止因 PSP 异常导致内核内存破坏。
         */
        if (psp == 0 || psp < CONFIG_SYS_DATA_ADDR ||
            psp >= CONFIG_SYS_DATA_ADDR + CONFIG_SYS_DATA_SIZE ||
            task->sig_restorer == NULL) {
            task->sig_pending &= ~(1UL << sig);
            if (signal_is_fatal_default(sig))
                mk_task_kill(task);
            return;
        }

        psp_hw = (uint32_t *)psp;

        /*
         * 保存完整上下文到内核内存。
         *
         * entry_frame_t.ef_hard 中的 r12/lr/pc/xpsr 是内核构造的值
         * （r12=kernel_r12, lr=syscall_exit, pc=syscall_kernel_entry），
         * 而非用户原始值。用户原始值在 PSP 帧中。
         *
         * 因此：先保存 entry（含正确的用户 r4-r11 和 r0-r3），
         * 再用 PSP 帧中的用户值覆盖 ef_hard 的 r12/lr/pc/xpsr。
         */
        cur->saved_signal_ef = *entry;

        /* 用 PSP 帧中的用户原始值覆盖 ef_hard 内核值 */
        cur->saved_signal_ef.ef_hard.r12  = psp_hw[4];  /* 用户 r12 */
        cur->saved_signal_ef.ef_hard.lr   = psp_hw[5];  /* 用户 lr   */
        cur->saved_signal_ef.ef_hard.pc   = psp_hw[6];  /* 用户 pc   */
        cur->saved_signal_ef.ef_hard.xpsr = psp_hw[7];  /* 用户 xPSR */
        /* r0-r3 在 ef_hard 中已是用户原值（来自 SVC 入口 CPU 寄存器），
         * 其中 r0 已被 syscall_entry 写为返回值，保留此值用于 sigreturn。 */

        cur->saved_signal_psp = psp;
        cur->current_signal = sig;

        /* 清除 pending 位 */
        task->sig_pending &= ~(1UL << sig);

        /* handler 执行期间屏蔽当前信号 */
        cur->sig_mask |= (1UL << sig);

        /*
         * 修改用户 PSP 硬件帧：
         *   [0]=sig (r0), [1-4]=r1-r3/r12, [5]=restorer (lr),
         *   [6]=handler (pc), [7]=0x01000000 (xpsr, Thumb)
         */
        psp_hw[0] = (uint32_t)sig;                      /* r0 = 信号号 */
        psp_hw[1] = 0;                                   /* r1 */
        psp_hw[2] = 0;                                   /* r2 */
        psp_hw[3] = 0;                                   /* r3 */
        psp_hw[4] = 0;                                   /* r12 */
        psp_hw[5] = (uint32_t)task->sig_restorer;       /* lr = sigreturn 蹦床 */
        psp_hw[6] = (uint32_t)handler;                   /* pc = 信号 handler */
        psp_hw[7] = 0x01000000;                          /* xpsr = Thumb 模式 */

        /*
         * 同步修改 MSP entry_frame_t 的 ef_hard：
         * syscall_ret_user 从 ef_hard.rg0[0] 读取返回值写到 PSP[0]，
         * 并依赖 ef_hard 构造异常返回帧（虽然最终硬件从 PSP 弹出）。
         * 保持两个副本一致。
         */
        entry->ef_hard.rg0[0] = (uint32_t)sig;
        entry->ef_hard.rg0[1] = 0;
        entry->ef_hard.rg0[2] = 0;
        entry->ef_hard.rg0[3] = 0;
        entry->ef_hard.r12    = 0;
        entry->ef_hard.lr     = (umword_t)task->sig_restorer;
        entry->ef_hard.pc     = (umword_t)handler;
        entry->ef_hard.xpsr   = 0x01000000;

        /*
         * r4-r11 保持原有值（AAPCS callee-saved，handler 会自行保存/恢复）。
         * entry->regs[8] 不修改，让 syscall_ret_user 的 LDM 恢复原值。
         */
    }
}

#endif /* CONFIG_SIGNAL */
