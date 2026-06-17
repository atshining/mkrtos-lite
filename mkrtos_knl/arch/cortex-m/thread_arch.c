#include <types.h>
#include <asm/thread_arch.h>
#include <asm/regs.h>
#include <thread.h>
#include <scheduler.h>

void sched_defer_cleanup(thread_t *dying);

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
 * @brief 架构相关的线程退出处理函数
 *
 * 在线程退出时执行架构特定的清理操作。
 * 线程的内存不在此时释放，而是延迟到 schde_to() 中
 * （线程上下文已完全保存后）安全释放，避免 use-after-free。
 *
 * @param 无x
 * @return 无（永远不返回）
 */
void thread_exit_arch(void)
{
    mword_t status;
    thread_t *cur_th = thread_get_current();

    status = cpulock_lock();

    /*
     * 设置状态为 SUSPEND | DYING：
     * - THREAD_SUSPEND 满足 scheduler_del 的前置条件断言
     * - THREAD_DYING   标记由 schde_to() 在上下文保存后安全释放
     */
    thread_set_state(cur_th, THREAD_SUSPEND);
    thread_add_state(cur_th, THREAD_DYING);

    /* 从就绪队列移除，确保不再被调度 */
    scheduler_del(&cur_th->sche);

    /*
     * 加入僵尸队列延迟释放 TCB 和内核栈。
     * 不能在当前上下文中直接调用 kmem_free — MSP 正指向
     * 待释放的栈。僵尸队列由空闲线程（优先级最低、已切换
     * 到自己的栈上）统一回收。
     */
    sched_defer_cleanup(cur_th);

    /* 触发上下文切换，不会返回 */
    thread_schedule();
    cpulock_set(status);

    /*
     * 正常情况下 PendSV 在此处立即触发，永远不会到达下面的代码。
     * 如果因任何原因 PendSV 未能触发（如就绪队列为空），
     * 死循环防止当前函数返回后递归重入自身导致栈溢出 HardFault。
     */
    while (1)
    {
        /* PendSV 触发前不应到达此处 */
        cpu_sleep();
    }
}
void thread_knl_ef_set(thread_t *cur_th, void *pc, umword_t rg0)
{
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
    cur_th->sp.primask = 0;           // 新线程中断使能
}
