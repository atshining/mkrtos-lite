#include <types.h>
#include <asm/thread_arch.h>
#include <asm/regs.h>
#include <thread.h>
#include <scheduler.h>

void sched_defer_cleanup(mk_thread_t *dying);

/**
 * @brief 新线程入口蹦床 — 开中断后跳转到真正的入口
 *
 * 所有新线程初始 PC 指向此函数。R1 保存真正的入口地址
 * （由 thread_knl_ef_set 设置 rg0[1]），R0 为入口参数。
 * CPSIE I 后 BX R1 跳转，避免汇编切换中恢复 PRIMASK
 * 引入的 PendSV 抢占窗口。
 */
__attribute__((naked)) static void thread_trampoline(void)
{
    __asm__ __volatile__(
        "cpsie i\n"      /* 使能中断 */
        "bx r1\n"        /* 跳转到真正的入口 (R0=arg 已就绪) */
    );
}

void thread_sche_arch(void)
{
    // 开启pensv中断
    write_reg(REG1_ADDR, 0x10000000);
    preemption();
}
/**
 * @brief 线程退出的公共逻辑
 *
 * 标记当前线程为 DYING、从就绪队列移除、加入僵尸队列、触发 PendSV。
 * 线程的 TCB 和内核栈由 idle 线程通过 sched_reap_zombies 延迟回收。
 *
 * 调用者根据上下文选择返回或死循环：
 * - thread_exit_arch:  调用后 while(1) 兜底（线程正常退出路径）
 * - fault_kill_current_thread: 调用后 return（fault handler ISR 路径，
 *   由 BX LR 异常返回尾链 PendSV）
 */
static void thread_exit_common(void)
{
    mword_t status;
    mk_thread_t *cur_th = mk_thread_get_current();

    status = mk_cpulock_lock();

    /*
     * 设置状态为 SUSPEND | DYING：
     * - MK_THREAD_SUSPEND 满足 mk_scheduler_del 的前置条件断言
     * - MK_THREAD_DYING   标记由 schde_to() 在上下文保存后安全释放
     */
    mk_thread_set_state(cur_th, MK_THREAD_SUSPEND);
    mk_thread_add_state(cur_th, MK_THREAD_DYING);

    /* 从就绪队列移除，确保不再被调度 */
    mk_scheduler_del(&cur_th->sche);

    /*
     * 加入僵尸队列延迟释放 TCB 和内核栈。
     * 不能在当前上下文中直接调用 mk_kmem_free — MSP 正指向
     * 待释放的栈。僵尸队列由空闲线程（优先级最低、已切换
     * 到自己的栈上）统一回收。
     */
    sched_defer_cleanup(cur_th);

    /* 触发上下文切换 */
    mk_thread_schedule();
    mk_cpulock_set(status);
}

/**
 * @brief 架构相关的线程退出处理函数（正常退出路径）
 *
 * 在线程的入口函数返回或被 mk_thread_delete 调用时执行。
 * 调用 thread_exit_common() 完成退出标记和 PendSV 触发，
 * 然后进入死循环兜底 — PendSV 应在 mk_thread_schedule()
 * 返回后立即触发，正常不会到达 while(1)。
 *
 * @return 无（永远不返回）
 */
void thread_exit_arch(void)
{
    thread_exit_common();

    /*
     * 正常情况下 PendSV 在 mk_thread_schedule() 返回后立即触发
     * （尾链或抢占），永远不会到达下面的代码。
     * 如果因任何原因 PendSV 未能触发（如就绪队列为空），
     * 死循环防止当前函数返回后递归重入自身导致栈溢出 HardFault。
     */
    while (1)
    {
        /* PendSV 触发前不应到达此处 */
        cpu_sleep();
    }
}

/**
 * @brief 从 fault handler (ISR/Handler 模式) 中强制终止当前线程
 *
 * 与 thread_exit_arch 逻辑相同但不死循环 — 调用后返回 fault handler，
 * 由 BX LR 异常返回触发 PendSV 尾链接管下一线程。
 *
 * 仅在 mkrtos_fault_handler_finish 确认故障发生在用户态 (PSP) 后调用。
 */
void fault_kill_current_thread(void)
{
    thread_exit_common();
    /* 返回 fault handler → BX LR 异常返回 → PendSV 尾链 */
}
void thread_knl_ef_set(mk_thread_t *cur_th, void *pc, umword_t rg0)
{
#ifdef MKRTOS_USE_FPU
    /* 清零 s16-s31 TCB 保存区 */
    for (int i = 0; i < 8; i++)
        cur_th->sp.fpu_high[i] = 0;
#endif
    entry_frame_t *cur_pf = ((entry_frame_t *)((char *)cur_th->k_stack + cur_th->k_stack_size)) - 1;

    cur_pf->ef_hard.xpsr = 0x01000000L;
    cur_pf->ef_hard.lr = (umword_t)thread_exit_arch; //!< 线程退出时调用的函数
    /*
     * 新线程经 trampoline 启动：PC → thread_trampoline（CPSIE I），
     * R1 保存真正的入口地址（BX R1 跳转），R0 为入口参数。
     */
    cur_pf->ef_hard.pc = (umword_t)thread_trampoline | 0x1;
    cur_pf->ef_hard.rg0[0] = rg0;              // R0 = 入口参数
    cur_pf->ef_hard.rg0[1] = (umword_t)pc | 0x1; // R1 = 真正的入口

    cur_th->sp.knl_sp = (char *)cur_pf; // 设置内核栈
    cur_th->sp.user_sp = 0;
    cur_th->sp.ctrl_reg = 0xfffffff9; // 特权模式
}

/**
 * @brief 设置用户态线程的初始上下文
 *
 * 在用户栈顶部构建 entry_frame_t (0x40 bytes) 以及 argc/argv (0x08 bytes)。
 * 总占用 0x48 bytes, user_sp 指向 entry_frame_t 中的 R4 (regs[0])。
 *
 * PendSV 恢复此线程时: LDM user_sp, {R4-R11} → PSP = user_sp + 0x20 →
 * 硬件弹栈 8 words → PSP = user_sp + 0x40 = user_sp_top,
 * 即 argc/argv 所在位置 (sp[0]=argc, sp[1]=argv)。_start_c_init 从 sp[0]/sp[1] 读取。
 *
 * @param th           线程对象 (k_stack 必须已分配)
 * @param entry_pc     用户态入口地址 (_start_ flash 地址)
 * @param ram_base     用户 RAM 基址 → 存入 R9 (regs[5])
 * @param user_sp_top  用户栈顶地址 (最高地址)
 * @param argc         参数个数
 * @param argv         参数向量 (须指向用户可访问的 RAM)
 */
void thread_user_ef_set(mk_thread_t *th, void *entry_pc, umword_t ram_base,
                        void *user_sp_top, int argc, char **argv)
{
#ifdef MKRTOS_USE_FPU
    for (int i = 0; i < 8; i++)
        th->sp.fpu_high[i] = 0;
#endif
    /*
     * 栈布局 (高地址在上):
     *   user_sp_top + 4 → argv (char **)
     *   user_sp_top     → argc (int)
     *   user_sp_top - 8 → [xPSR] ┐
     *                     [PC]   │ entry_frame_hard_t (0x20)
     *                     [LR]   │ 硬件异常返回时弹栈
     *                     [R12]  │
     *                     [R3-R0]┘
     *   user_sp_top-0x28→ [R11]  ┐
     *                     [R10]  │
     *                     [R9]   │ = ram_base
     *                     [R8]   │ regs[8] (0x20)
     *                     [R7]   │ PendSV LDM 手动恢复
     *                     [R6]   │
     *                     [R5]   │
     *   user_sp_top-0x48→ [R4]   ┘ ← th->sp.user_sp
     *
     * entry_frame_t 实际占用 0x40 bytes。
     * entry_frame_t 之后 (ef + 1): offset 0x40 → argc, offset 0x44 → argv
     */
    entry_frame_t *ef = (entry_frame_t *)((char *)user_sp_top - sizeof(entry_frame_t));

    /* 清零整个 entry_frame */
    for (int i = 0; i < 8; i++)
        ef->regs[i] = 0;
    ef->ef_hard.rg0[0] = 0;
    ef->ef_hard.rg0[1] = 0;
    ef->ef_hard.rg0[2] = 0;
    ef->ef_hard.rg0[3] = 0;
    ef->ef_hard.r12 = 0;
    ef->ef_hard.lr  = (umword_t)thread_exit_arch;
    ef->ef_hard.pc  = (umword_t)entry_pc | 1;  /* Thumb bit */
    ef->ef_hard.xpsr = 0x01000000L;

    /* R9 = ram_base (regs[5] 对应 r9) */
    ef->regs[5] = ram_base;

    /* argc / argv 放在 entry_frame_t 之后 (ef + 1 即 ef 之后 0x40 bytes)
     * sp[0]=argc, sp[1]=argv[0], ..., sp[argc]=argv[argc-1], sp[argc+1]=NULL */
    *(int *)(ef + 1) = argc;
    {
        char **sp_argv = (char **)((char *)(ef + 1) + sizeof(int));
        if (argv)
        {
            for (int i = 0; i < argc; i++)
                sp_argv[i] = argv[i];
        }
        sp_argv[argc] = NULL;
    }

    /* 设置 sp_info_t */
    th->sp.user_sp  = ef;                           /* 指向 R4 */
    th->sp.knl_sp   = (char *)th->k_stack + th->k_stack_size; /* 内核栈顶 */
    th->sp.ctrl_reg = 0xFFFFFFFD;                   /* 非特权 PSP */
}

/**
 * @brief 调用线程的延迟回调并清除
 *
 * 由 deferred_callback_entry 蹦床在特权 Thread 模式下调用。
 * 先保存 cb 指针到局部变量，清除字段后再调用 — 防止回调中递归触发。
 *
 * @param th 当前线程（调用 mk_thread_get_current() 获取）
 */
void deferred_callback_dispatch(mk_thread_t *th)
{
    mk_thread_deferred_cb_t cb = th->deferred_cb;
    if (cb)
    {
        th->deferred_cb = NULL;
        _dmb(ish);
        cb(th);
        /* cb 可能调用 thread_exit_arch() 永不返回 */
    }
}
