
#include <scheduler.h>
#include <types.h>
#include <thread.h>
#include <util.h>
#include <atomics.h>
#include <asm/mpu.h>
#include <asm/irq.h>
#include <kobject.h>
#include <cpulock.h>
#include <slist.h>
#include <task.h>
#include <printk.h>
#include <assert.h>

/* 蹦床入口符号（定义在 sche.S） */
extern void deferred_callback_entry(void);

static mk_slist_head_t zombie_list = SLIST_HEAD_INIT(zombie_list);

/*
 * 将死亡线程加入僵尸队列，延迟到空闲线程中安全回收。
 * 不能在 thread_exit_arch 中直接释放 — MSP 正指向待释放的栈。
 */
void sched_defer_cleanup(mk_thread_t *dying)
{
    mword_t s = mk_cpulock_lock();
    mk_slist_add_append(&zombie_list, &dying->del_node);
    mk_cpulock_set(s);
}

/*
 * 回收僵尸队列中的所有死亡线程。
 * 在空闲线程（优先级最低）中调用，此时 MSP 已切换到空闲线程栈，
 * 释放任意线程的栈和 TCB 都是安全的。
 */
void sched_reap_zombies(void)
{
    mk_slist_head_t *pos;
    mk_thread_t *th;
    bool_t need_resched = FALSE;

    /*
     * 逐出处理：每次持锁取头部节点，释放后再做清理。
     * 不能一次取出全部再遍历 — mk_slist_del 更新的是节点内
     * 指向全局 zombie_list 的指针，对栈上拷贝无效。
     */
    for (;;)
    {
        mword_t s = mk_cpulock_lock();
        if (mk_slist_is_empty(&zombie_list))
        {
            mk_cpulock_set(s);
            break;
        }
        pos = mk_slist_first(&zombie_list);
        mk_slist_del(pos);
        mk_cpulock_set(s);

        th = container_of(pos, mk_thread_t, del_node);
        need_resched |= mk_kobject_list_remove(&th->kobj);
    }

    /* 若回收过程中唤醒了更高优先级的线程，主动让出 CPU */
    if (need_resched)
        mk_thread_schedule();
}

sp_info_t *schde_to(void *usp, void *ksp, umword_t ctrl_reg)
{
    mk_scheduler_t *sche = mk_scheduler_get_current();

    mk_sched_t *next = sche->next_sche;
    assert(next);
    mk_thread_t *next_th = container_of(next, mk_thread_t, sche);

    assert(next_th->magic == MK_THREAD_MAGIC);

#if IS_ENABLED(CONFIG_THREAD_STAT)
    /* CPU 时间统计 — 单次读取时间戳，切出/切入共享 */
    uint64_t now_ns = mk_time_now_ns();
#endif

    mk_thread_t *cur_th = mk_thread_get_current();
    if (cur_th)
    {
        cur_th->sp.knl_sp = ksp;
        cur_th->sp.user_sp = usp;
        cur_th->sp.ctrl_reg = ctrl_reg;

#if IS_ENABLED(CONFIG_CPU_HAS_FPU)
        /* 保存当前线程的 s16-s31 到 TCB */
        __asm__ __volatile__(
            ".fpu fpv4-sp-d16\n"
            "add r12, %0, #16\n"
            "vstmia r12, {d8-d15}\n"
            :
            : "r"(&cur_th->sp)
            : "r12", "memory"
        );
#endif

        
#if IS_ENABLED(CONFIG_THREAD_STAT)
        /* 累计当前线程的 CPU 运行时间 */
        cur_th->runtime_ns += now_ns - cur_th->last_sched_ns;
#endif
    }
    sche->cur_sche = next;
    mpu_switch_to();

    /* TLS 槽写入: schde_to 上下文切换时更新 */
    mk_task_t *tk = next_th->tk;
    if (tk && tk->tls_header_addr && next_th->pthread_ptr) {
        uint32_t *slot = (uint32_t *)tk->tls_header_addr;
        slot[1] = (uint32_t)next_th->pthread_ptr;
    }

#if IS_ENABLED(CONFIG_THREAD_STAT)
    /* 新线程的 bookkeeping: 记录切入时间与调度次数 */
    next_th->last_sched_ns = now_ns;
    next_th->sched_count++;
#endif

    /* ================================================================
     * 延迟回调重定向
     *
     * 若 next_th 有待处理的 deferred_cb，修改其栈帧使 PendSV 异常返回后
     * 进入 deferred_callback_entry 蹦床（特权 Thread MSP 模式）。
     *
     * 用户线程：需将 entry_frame 从用户栈拷贝到内核栈，
     * 因为 PendSV 内核路径从 knl_sp 恢复 R4-R11。
     * 内核线程：ef_hard 已在内核栈上，原地修改即可。
     * ================================================================ */
    /*
     * 只有当线程不在系统调用内部时才通过 PendSV 路径重定向。
     * 若线程正在执行 syscall，推迟到 syscall_entry 末尾的
     * post-syscall 安全点处理，避免破坏内核数据结构的中间状态。
     */
    if (next_th->deferred_cb && !next_th->in_syscall)
    {
        int is_user = (next_th->sp.ctrl_reg & 4) != 0;

        if (is_user)
        {
            /* 从用户栈拷贝 entry_frame 到内核栈 */
            entry_frame_t *user_ef = (entry_frame_t *)next_th->sp.user_sp;
            entry_frame_t *knl_ef  = (entry_frame_t *)(
                (char *)next_th->sp.knl_sp - sizeof(entry_frame_t));
            __builtin_memcpy(knl_ef, user_ef, sizeof(entry_frame_t));

            /* R1 = 原始 PC（蹦床通过 bx r1 返回原路径） */
            knl_ef->ef_hard.rg0[1] = knl_ef->ef_hard.pc;
            knl_ef->ef_hard.pc      = (umword_t)&deferred_callback_entry;

            /* 强制 PendSV 走内核路径（特权 MSP），确保蹦床可访问内核数据 */
            next_th->sp.knl_sp   = knl_ef;
            next_th->sp.ctrl_reg = 0xFFFFFFF9;
        }
        else
        {
            /* 内核线程：ef_hard 已在内核栈上 */
            entry_frame_t *ef = (entry_frame_t *)next_th->sp.knl_sp;
            ef->ef_hard.rg0[1] = ef->ef_hard.pc;
            ef->ef_hard.pc      = (umword_t)&deferred_callback_entry;
            /* ctrl_reg 已是 0xFFFFFFF9，无需修改 */
        }
    }

    /*
     * 硬件栈边界检测 (PSPLIM)：在 PendSV 恢复线程上下文之前设置。
     *
     * - 用户线程 → PSPLIM = 用户栈底，硬件在 PSP < PSPLIM 时触发
     *   UsageFault (STKOF)，零开销捕获栈溢出。
     * - 内核线程 → PSPLIM = 0（禁用，内核线程使用 MSP）。
     *
     * 必须在 deferred_cb 重定向之后调用，因为重定向可能将用户线程
     * 转为内核路径 (ctrl_reg = 0xFFFFFFF9)。
     */
    {
        int is_user = (next_th->sp.ctrl_reg & 4) != 0;
        if (is_user && next_th->usp_stack_low && next_th->usp_stack_size > 0)
        {
            psplim_set((uint32_t)(umword_t)next_th->usp_stack_low);
        }
        else
        {
            psplim_clear();
        }
    }

    /*
     * sp_info_t 完整性校验：验证内核栈/用户栈指针在合法范围内。
     *
     * 若邻接线程的内核栈溢出破坏了本线程 TCB 中的 sp_info_t，
     * 此检查可在 PendSV 设置 PSP/MSP 之前捕获到异常值，避免
     * 硬件以垃圾 SP 执行弹栈导致 IACCVIOL (PC=0) 等难以定位的故障。
     */
    {
        int is_user = (next_th->sp.ctrl_reg & 4) != 0;
        umword_t knl_bottom = (umword_t)next_th->k_stack;
        umword_t knl_top    = knl_bottom + next_th->k_stack_size;

        /* 内核栈指针必须在 [k_stack, k_stack + k_stack_size] 内 */
        if ((umword_t)next_th->sp.knl_sp < knl_bottom ||
            (umword_t)next_th->sp.knl_sp > knl_top)
        {
            mk_printk_direct("FATAL: thread %d knl_sp 0x%lx outside "
                      "k_stack [0x%lx, 0x%lx], TCB may be corrupted\n",
                      next_th->tid,
                      (unsigned long)next_th->sp.knl_sp,
                      (unsigned long)knl_bottom,
                      (unsigned long)knl_top);
            assert(!"sp_info knl_sp corruption detected");
        }

        /* 用户线程还需校验用户栈指针 */
        if (is_user)
        {
            umword_t usr_low, usr_high;

            if (next_th->usp_stack_low && next_th->usp_stack_size > 0)
            {
                usr_low  = (umword_t)next_th->usp_stack_low;
                usr_high = usr_low + next_th->usp_stack_size;
            }
            else if (next_th->usp_size > 0)
            {
                usr_low  = (umword_t)next_th->usp_bottom;
                usr_high = usr_low + next_th->usp_size;
            }
            else
            {
                /* 无用户栈信息，跳过检查（内核线程伪装或初始化中） */
                usr_low  = 0;
                usr_high = (umword_t)-1;
            }

            if (usr_low != 0 &&
                ((umword_t)next_th->sp.user_sp < usr_low ||
                 (umword_t)next_th->sp.user_sp > usr_high))
            {
                /*FIXME:用户栈越界不能挂内核，应该通知进程，或者其它处理方式 */
                mk_printk_direct("FATAL: thread %d user_sp 0x%lx outside "
                          "user_stack [0x%lx, 0x%lx], TCB may be corrupted\n",
                          next_th->tid,
                          (unsigned long)next_th->sp.user_sp,
                          (unsigned long)usr_low,
                          (unsigned long)usr_high);
                // assert(!"sp_info user_sp corruption detected");
            }
        }
    }

#if IS_ENABLED(CONFIG_CPU_HAS_FPU)
    /* 恢复下一线程的 s16-s31 */
    __asm__ __volatile__(
        ".fpu fpv4-sp-d16\n"
        "add r12, %0, #16\n"
        "vldmia r12, {d8-d15}\n"
        :
        : "r"(&next_th->sp)
        : "r12", "memory"
    );
#endif

    return &next_th->sp;
}
