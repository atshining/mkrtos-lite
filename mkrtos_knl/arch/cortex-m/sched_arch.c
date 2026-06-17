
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

static slist_head_t zombie_list = SLIST_HEAD_INIT(zombie_list);

/*
 * 将死亡线程加入僵尸队列，延迟到空闲线程中安全回收。
 * 不能在 thread_exit_arch 中直接释放 — MSP 正指向待释放的栈。
 */
void sched_defer_cleanup(thread_t *dying)
{
    mword_t s = cpulock_lock();
    slist_add_append(&zombie_list, &dying->kobj.node);
    cpulock_set(s);
}

/*
 * 回收僵尸队列中的所有死亡线程。
 * 在空闲线程（优先级最低）中调用，此时 MSP 已切换到空闲线程栈，
 * 释放任意线程的栈和 TCB 都是安全的。
 */
void sched_reap_zombies(void)
{
    slist_head_t *pos;
    kobject_t *kobj;

    /*
     * 逐出处理：每次持锁取头部节点，释放后再做清理。
     * 不能一次取出全部再遍历 — slist_del 更新的是节点内
     * 指向全局 zombie_list 的指针，对栈上拷贝无效。
     */
    for (;;)
    {
        mword_t s = cpulock_lock();
        if (slist_is_empty(&zombie_list))
        {
            cpulock_set(s);
            break;
        }
        pos = slist_first(&zombie_list);
        slist_del(pos);
        cpulock_set(s);

        kobj = container_of(pos, kobject_t, node);
        kobject_list_remove(kobj);
    }
}

void PendSV_Handler(void)
{
    thread_sche_arch_direct();
}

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
        cur_th->sp.knl_sp = ksp;
        cur_th->sp.user_sp = usp;
        cur_th->sp.ctrl_reg = ctrl_reg;
        if (arch_get_irq_hard_num() == 0)
            __asm__ __volatile__("MRS %0, PRIMASK" : "=r"(cur_th->sp.primask));
        else
            cur_th->sp.primask = 0;
    }
    sche->cur_sche = next;
    mpu_switch_to();

    return &next_th->sp;
}
