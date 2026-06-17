/**
 * @file scheduler.c
 * @author ATShining (1358745329@qq.com)
 * @brief
 * @version 0.1
 * @date 2023-09-29
 *
 * @copyright Copyright (c) 2023
 *
 */
#include <scheduler.h>
#include <assert.h>
#include <auto_call.h>
#include <thread.h>
#include <util.h>
#include <arch.h>
#include <per_cpu.h>
PER_CPU(scheduler_t, scheduler);

void scheduler_reset(void)
{
    scheduler_t *sched = scheduler_get_current();

    sched->next_sche = NULL;
}

scheduler_t *scheduler_get_current(void)
{
    return pre_cpu_get_current_cpu_var(&scheduler);
}
scheduler_t *scheduler_get_cpu(int inx)
{
    return pre_cpu_get_var_cpu(inx, &scheduler);
}
void scheduler_init(void)
{
    scheduler_t *sched;
    for (int j = 0; j < CONFIG_CPU; j++)
    {
        sched = scheduler_get_cpu(j);
        sched->cur_sche = NULL;
        sched->next_sche = NULL;
        sched->max_prio = -1;
        sched->last_schedule_tick = 0;
        for (int i = 0; i < PRIO_MAX; i++)
        {
            slist_init(&(sched->prio_list[i]));
        }
        spinlock_init(&(sched->lock));
    }
}
// INIT_LOW_HARD(scheduler_init);

static mword_t scheduler_lock(scheduler_t *sched)
{
    return spinlock_lock(&sched->lock);
}

static void scheduler_unlock(scheduler_t *sched, mword_t status)
{
    spinlock_set(&sched->lock, status);
}

bool_t scheduler_add(sched_t *node)
{
    int cpu = arch_get_current_cpu_id();
    int ret = 0;
    thread_t *node_th = container_of(node, thread_t, sche);

    mword_t status;
    status = scheduler_lock(scheduler_get_cpu(cpu));

    assert(thread_get_status(node_th) & THREAD_READY);
    scheduler_t *sched = scheduler_get_cpu(cpu);
    assert(node->prio >= 0);
    assert(node->prio < PRIO_MAX);

    if (node->prio > sched->max_prio)
    {
        /** 更新最大优先级和当前调度节点 */
        sched->max_prio = node->prio;
        sched->next_sche = NULL;
        ret = 1;
    }

    MK_SET_BIT(sched->bitmap[node->prio / PRIO_MAX], node->prio % PRIO_MAX);

    slist_add(&(sched->prio_list[node->prio]), &node->node);
    scheduler_unlock(scheduler_get_cpu(cpu), status);
    return ret;
}

void scheduler_del(sched_t *node)
{
    scheduler_t *sched = scheduler_get_current();
    thread_t *th = container_of(node, thread_t, sche);
    mword_t status;

    status = scheduler_lock(sched);
    assert(cpulock_get_status());
    assert(thread_get_status(th) & THREAD_SUSPEND);
    assert(node->prio >= 0);
    assert(node->prio < PRIO_MAX);

    /*
     * 在 slist_del() 之前保存后继节点，用于更新 next_sche 的
     * RR 位置。slist_del() 现在调用 slist_init() 重置被删除节点，
     * 因此不能再依赖悬空指针做 RR 遍历。
     */
    slist_head_t *next_in_list = node->node.next;
    bool_t next_sche_points_here = (sched->next_sche == node);

    slist_del(&node->node);

    if (slist_is_empty(&sched->prio_list[node->prio]))
    {
        MK_CLR_BIT(sched->bitmap[node->prio / PRIO_MAX], node->prio % PRIO_MAX);
        for (mword_t i = (PRIO_MAX / WORD_BITS - 1); i >= 0; i--)
        {
            int ret = clz(sched->bitmap[i]);
            if (ret != WORD_BITS)
            {
                int max_prio = (i + 1) * WORD_BITS - ret - 1;
                assert(!slist_is_empty(&sched->prio_list[max_prio]));
                sched->max_prio = max_prio;
                break;
            }
        }
        sched->next_sche = NULL;
    }
    else if (next_sche_points_here)
    {
        /*
         * next_sche 指向被删除节点，将其推进到后继节点。
         * 若后继是链表头（被删除节点是尾节点），
         * 从头节点开始新一轮 RR。
         */
        if (next_in_list == &(sched->prio_list[node->prio]))
        {
            next_in_list = slist_first(&sched->prio_list[node->prio]);
        }
        sched->next_sche = container_of(next_in_list, sched_t, node);
    }
    scheduler_unlock(sched, status);
}

sched_t *scheduler_next(void)
{
    int cpu = arch_get_current_cpu_id();
    scheduler_t *sche = scheduler_get_cpu(cpu);
    sched_t *next_sch = NULL;
    slist_head_t *next = NULL;
    mword_t status;

    assert(cpulock_get_status());

    status = scheduler_lock(sche);
    if (sche->next_sche == NULL || slist_is_empty(&sche->next_sche->node))
    {
        /*
         * 从 max_prio 链表取第一个节点。
         * 若链表为空（位图与实际状态不一致的防御），
         * 必须回退到非空优先级，否则 container_of(head)
         * 会产出垃圾指针。
         */
        next = slist_first(&sche->prio_list[sche->max_prio]);
        if (next == &(sche->prio_list[sche->max_prio]))
        {
            /* 所有优先级链表均为空 — 不应发生（idle 始终存在） */
            assert(0);
        }
    }
    else
    {
        next = sche->next_sche->node.next;
        if (next == &(sche->prio_list[sche->max_prio]))
        {
            next = slist_first(&sche->prio_list[sche->max_prio]);
        }
    }
    next_sch = container_of(next, sched_t, node);
    assert(next_sch->prio < PRIO_MAX);
    sche->next_sche = next_sch;
    /*
     * 在此记录新线程的调度时刻，而非在 sched_arch.c 的上下文切换中。
     * last_schedule_tick 是调度器概念（决定时间片何时到期），
     * 不应与架构相关的上下文切换逻辑耦合。scheduler_next() 是
     * 所有调度路径的必经之路，在此处统一更新可确保一致性。
     */
    sche->last_schedule_tick = sys_tick_cnt_get();
    scheduler_unlock(sche, status);
    return next_sch;
}

/**
 * @brief 时间片到期检查
 *
 * 检查当前线程的同优先级链表中是否存在其他就绪线程，
 * 且当前线程运行时间超过 CONFIG_TIME_SLICE_TICKS 时返回 TRUE。
 *
 * 必须使用 cur_sche->prio 而非 max_prio：
 * 当前线程挂起后 max_prio 可能已降至其他值，
 * 此时时间片应检查当前线程所在的优先级链表。
 */
bool_t scheduler_timeslice_expired(void)
{
    scheduler_t *sche = scheduler_get_current();
    slist_head_t *first;
    mword_t status;

    /* 无当前线程 → 无需时间片 */
    if (!sche->cur_sche)
        return FALSE;

    status = scheduler_lock(sche);
    int prio = sche->cur_sche->prio;
    slist_head_t *prio_head = &sche->prio_list[prio];

    first = slist_first(prio_head);
    if (first == prio_head || first->next == prio_head) {
        scheduler_unlock(sche, status);
        return FALSE; /* 0 或 1 个线程在此优先级 */
    }

    umword_t now = sys_tick_cnt_get();
    umword_t elapsed = now - sche->last_schedule_tick;

    scheduler_unlock(sche, status);
    return elapsed >= CONFIG_TIME_SLICE_TICKS;
}

/**
 * @brief 检查同优先级是否存在其他就绪线程
 *
 * 用于 idle 循环等主动 yield 场景：WFI 会停止 SysTick，
 * 若存在同优先级线程，必须先 yield 而非 sleep。
 */
bool_t scheduler_same_prio_ready(void)
{
    scheduler_t *sche = scheduler_get_current();
    slist_head_t *prio_head;
    mword_t status;
    bool_t ret = FALSE;

    if (!sche->cur_sche)
        return FALSE;

    status = scheduler_lock(sche);
    prio_head = &sche->prio_list[sche->cur_sche->prio];

    if (slist_is_empty(prio_head)) {
        scheduler_unlock(sche, status);
        return FALSE;
    }

    ret = slist_first(prio_head)->next != prio_head;
    scheduler_unlock(sche, status);
    return ret;
}
