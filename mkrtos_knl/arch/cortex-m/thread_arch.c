#include <types.h>
#include <asm/thread_arch.h>
#include <asm/regs.h>
#include <thread.h>
void thread_sche_arch(void)
{
    // 开启pensv中断
    write_reg(REG1_ADDR, 0x10000000);
}
/**
 * @brief 架构相关的线程退出处理函数
 *
 * 在线程退出时执行架构特定的清理操作。
 *
 * @param 无x
 * @return 无
 */
void thread_exit_arch(void)
{
    mword_t status;
    thread_t *cur_th = thread_get_current();

    thread_set_state(cur_th, THREAD_DYING); // 标记线程将死亡
    status = cpulock_lock();
    kobject_list_remove(&cur_th->kobj);
    thread_suspend();
    cpulock_set(status);
}
void thread_knl_ef_set(thread_t *cur_th, void *pc, umword_t rg0)
{
    entry_frame_t *cur_pf = ((entry_frame_t *)((char *)cur_th->k_stack + cur_th->k_stack_size)) - 1;

    cur_pf->ef_hard.xpsr = 0x01000000L;
    cur_pf->ef_hard.lr = (umword_t)thread_exit_arch; //!< 线程退出时调用的函数 TODO:
    cur_pf->ef_hard.pc = (umword_t)pc | 0x1;
    cur_pf->ef_hard.rg0[0] = rg0; // 传递一个参数

    cur_th->sp.knl_sp = (char *)cur_pf; // 设置内核栈
    cur_th->sp.user_sp = 0;
    cur_th->sp.ctrl_reg = 0xfffffff9; // 特权模式
}
