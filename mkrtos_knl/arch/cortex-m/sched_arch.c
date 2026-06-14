
#include <scheduler.h>
#include <types.h>
#include <thread.h>
#include <util.h>
#include <atomics.h>
#include <asm/mpu.h>
#include <asm/irq.h>

void PendSV_Handler(void)
{
    // PendSV异常处理函数，用于线程切换
    thread_sche_arch_direct();
}
/**
 * @brief 调度函数
 *
 * @param usp
 * @param ksp
 * @param ctrl_reg
 * @return sp_info_t*
 */
sp_info_t *schde_to(void *usp, void *ksp, umword_t ctrl_reg)
{
    thread_t *g_dying_thread = NULL;
    scheduler_t *sche = scheduler_get_current();

    sched_t *next = sche->next_sche;
    assert(next);
    thread_t *next_th = container_of(next, thread_t, sche);

    assert(next_th->magic == THREAD_MAGIC);

    thread_t *cur_th = thread_get_current();
    if (cur_th)
    {
        /** 保存当前线程的栈信息*/
        cur_th->sp.knl_sp = ksp;
        cur_th->sp.user_sp = usp;
        cur_th->sp.ctrl_reg = ctrl_reg;
        /**
         * 保存当前 PRIMASK，供直接调度恢复时使用。
         * 仅在线程模式下保存：PendSV (handler 模式) 通过 CPSIE I
         * 恢复中断，此处设 0 确保后续直接恢复时中断使能。
         */
        if (arch_get_irq_hard_num() == 0)
            __asm__ __volatile__("MRS %0, PRIMASK" : "=r"(cur_th->sp.primask));
        else
            cur_th->sp.primask = 0;

        /**
         * 标记待清理线程（不在此处释放 — 栈仍在使用中）。
         * 实际释放由 sched_cleanup_dying() 在下一个线程的
         * 栈上安全执行。
         */
        if (thread_get_status(cur_th) & THREAD_DYING)
        {
            assert(thread_get_status(cur_th) & THREAD_SUSPEND);
            g_dying_thread = cur_th;
        }
    }
    sche->cur_sche = next;
    mpu_switch_to();

    /**
     * 清理死亡线程。
     * 此时 cur_sche 已更新为新线程，死亡线程的栈不再使用，
     * 可以安全释放其 TCB 和内核栈。
     */
    if (g_dying_thread)
    {
        thread_t *dying = g_dying_thread;
        g_dying_thread = NULL;
        kobject_list_remove(&dying->kobj);
    }

    return &next_th->sp;
}
