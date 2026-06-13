

#include <scheduler.h>
#include <types.h>
#include <thread.h>
#include <util.h>
#include <atomics.h>
#include <asm/mpu.h>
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
    }
    sche->cur_sche = next;
    mpu_switch_to();

    return &next_th->sp;
}
