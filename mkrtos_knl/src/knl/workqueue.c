/**
 * @file workqueue.c
 * @author ATShining (1358745329@qq.com)
 * @brief 工作队列机制实现
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 实现:
 *  - 每个 workqueue 有一个专用 worker 线程，按优先级降序处理 pending_list
 *  - 延迟工作通过内嵌 mk_timer_t 实现，到期在 SysTick ISR 中将工作
 *    移入 pending_list 并唤醒 worker
 *  - flush 使用 submit_seq/complete_seq 序列号屏障，回绕安全
 *  - 销毁时同步等待 worker 退出，防止 use-after-free
 *  - 支持 ISR 上下文提交工作（mk_thread_schedule_defer）
 *  - 支持静态初始化（mk_workqueue_init / mk_workqueue_deinit）
 */
#include <workqueue.h>
#include <thread.h>
#include <scheduler.h>
#include <cpulock.h>
#include <kmem.h>
#include <kobject.h>
#include <util.h>
#include <time.h>

/* ================================================================
 * 前向声明
 * ================================================================ */

static void worker_thread_entry(void *arg);
static bool_t delayed_work_timer_cb(mk_timer_t *tmr, void *arg);
static bool_t workqueue_release(mk_kobject_t *kobj);
static int schedule_work_inner(mk_workqueue_t *wq, mk_work_item_t *work, bool_t from_isr);
static void do_destroy_cleanup(mk_workqueue_t *wq);

/* ================================================================
 * pending_list_add_sorted — 按优先级降序插入 pending_list
 *
 * 高优先级在前（值大），同优先级 FIFO（追加到同优先级的尾部）。
 * ================================================================ */

static void pending_list_add_sorted(mk_slist_head_t *head, mk_work_item_t *work)
{
    mk_work_item_t *entry;

    mk_slist_foreach(entry, head, node)
    {
        if (work->prio > entry->prio)
        {
            /* 在第一个优先级更低的项之前插入 */
            mk_slist_add(entry->node.prev, &work->node);
            return;
        }
    }
    /* 优先级最低或队列为空，追加到尾部 (FIFO) */
    mk_slist_add_append(head, &work->node);
}

/* ================================================================
 * mk_work_item_init — 初始化工作项
 * ================================================================ */

void mk_work_item_init(mk_work_item_t *work, void (*func)(mk_work_item_t *work), int prio)
{
    mk_slist_init(&work->node);
    work->wq = NULL;
    work->func = func;
    work->state = MK_WORK_STATE_IDLE;
    work->prio = prio;
    mk_timer_init(&work->delay_timer, delayed_work_timer_cb, NULL);
}

/* ================================================================
 * mk_workqueue_create / mk_workqueue_init — 创建/初始化工作队列
 * ================================================================ */

static void workqueue_common_init(mk_workqueue_t *wq, const char *name,
                                  bool_t is_static)
{
    mk_kobject_init(&wq->kobj, MK_WORKQUEUE_KOBJ_TYPE);
    mk_kobject_set_name(&wq->kobj, name);

    mk_slist_init(&wq->pending_list);
    mk_slist_init(&wq->delayed_list);
    mk_wait_queue_init(&wq->worker_wq);
    mk_wait_queue_init(&wq->flush_wq);

    wq->submit_seq = 0;
    wq->complete_seq = 0;
    wq->destroyed = FALSE;
    wq->worker_exited = FALSE;
    wq->is_static = is_static;
    wq->current_work = NULL;
}

mk_workqueue_t *mk_workqueue_create(const char *name, int worker_prio, size_t stack_size)
{
    mk_workqueue_t *wq;
    mk_thread_t *worker;

    wq = (mk_workqueue_t *)mk_kmem_alloc_named(sizeof(mk_workqueue_t), name);
    if (!wq)
        return NULL;

    workqueue_common_init(wq, name, FALSE);

    worker = mk_thread_create_run(stack_size, worker_prio, worker_thread_entry, wq);
    if (!worker)
    {
        mk_kmem_free(wq);
        return NULL;
    }
    mk_kobject_set_name(&worker->kobj, name);
    wq->worker = worker;

    wq->kobj.release = workqueue_release;
    mk_kobject_list_add(&wq->kobj);

    return wq;
}

int mk_workqueue_init(mk_workqueue_t *wq, const char *name, int worker_prio, size_t stack_size)
{
    mk_thread_t *worker;

    workqueue_common_init(wq, name, TRUE);

    worker = mk_thread_create_run(stack_size, worker_prio, worker_thread_entry, wq);
    if (!worker)
        return -ENOMEM;

    mk_kobject_set_name(&worker->kobj, name);
    wq->worker = worker;

    /*
     * 静态初始化不注册到全局 kobject 列表（由调用者管理生命周期），
     * 也不设置 release 回调（wq 内存不由 kobject 系统释放）。
     */
    wq->kobj.release = NULL;

    return 0;
}

/* ================================================================
 * workqueue_release — kobject 引用计数归零时释放内存（仅动态创建）
 * ================================================================ */

static bool_t workqueue_release(mk_kobject_t *kobj)
{
    mk_workqueue_t *wq = container_of(kobj, mk_workqueue_t, kobj);
    mk_kmem_free(wq);
    return FALSE;
}

/* ================================================================
 * worker_thread_entry — worker 线程主循环
 * ================================================================ */

static void worker_thread_entry(void *arg)
{
    mk_workqueue_t *wq = (mk_workqueue_t *)arg;
    bool_t need_sched = FALSE;
    for (;;)
    {
        need_sched = FALSE;
        mword_t status = mk_cpulock_lock();

        if (wq->destroyed)
        {
            wq->worker_exited = TRUE;
            need_sched |= mk_wake_up_all(&wq->flush_wq);
            mk_cpulock_set(status);
            break;
        }

        /* 每次从队首取最高优先级工作 */
        while (!mk_slist_is_empty(&wq->pending_list))
        {
            mk_slist_head_t *first = mk_slist_first(&wq->pending_list);
            mk_work_item_t *work = container_of(first, mk_work_item_t, node);

            mk_slist_del(&work->node);
            mk_slist_init(&work->node);
            work->state = MK_WORK_STATE_RUNNING;
            wq->current_work = work;

            /* 开中断执行工作函数 */
            mk_cpulock_set(status);
            work->func(work);
            status = mk_cpulock_lock();

            wq->current_work = NULL;

            /*
             * 若回调内未自调度（state 仍为 RUNNING），正常完成；
             * 否则（state 已变为 PENDING 或 DELAYED），跳过重置，
             * 由 schedule_*_inner 中已设置的新状态和 wq 指针接管。
             */
            if (work->state == MK_WORK_STATE_RUNNING)
            {
                work->state = MK_WORK_STATE_IDLE;
                work->wq = NULL;
            }
            wq->complete_seq++;

            if (!mk_slist_is_empty(&wq->flush_wq.wait_list))
            {
                need_sched |= mk_wake_up_all(&wq->flush_wq);
            }
        }

        if (!wq->destroyed)
        {
            mk_thread_t *cur = mk_thread_get_current();
            cur->blocking_wq = &wq->worker_wq;
            mk_slist_add_append(&wq->worker_wq.wait_list, &cur->wait_node);
            mk_schedule_timeout(MK_WAIT_FOREVER);

            if (cur->blocking_wq == &wq->worker_wq)
            {
                mk_slist_del(&cur->wait_node);
                mk_slist_init(&cur->wait_node);
                cur->blocking_wq = NULL;
            }
        }

        mk_cpulock_set(status);

        if (need_sched) {
            mk_thread_schedule();
        }
    }
    if (need_sched) {
        mk_thread_schedule();
    }
}

/* ================================================================
 * delayed_work_timer_cb — 延迟工作定时器回调 (SysTick ISR 上下文)
 * ================================================================ */

static bool_t delayed_work_timer_cb(mk_timer_t *tmr, void *arg)
{
    mk_work_item_t *work = container_of(tmr, mk_work_item_t, delay_timer);
    mk_workqueue_t *wq = work->wq;
    (void)arg;

    if (work->state != WORK_STATE_DELAYED)
        return FALSE;

    mk_slist_del(&work->node);
    mk_slist_init(&work->node);

    work->state = WORK_STATE_PENDING;
    pending_list_add_sorted(&wq->pending_list, work);

    return mk_wake_up(&wq->worker_wq);
}

/* ================================================================
 * schedule_work_inner — 提交工作的公共逻辑
 * ================================================================ */

static int schedule_work_inner(mk_workqueue_t *wq, mk_work_item_t *work, bool_t from_isr)
{
    mword_t status;
    bool_t need_sched = FALSE;
    int ret = 0;

    status = mk_cpulock_lock();

    if (wq->destroyed)
    {
        ret = -EIDRM;
        goto out;
    }

    if (work->state != MK_WORK_STATE_IDLE)
    {
        /*
         * 允许回调内自调度：同一 work item 的回调可重新提交自身。
         * 需同时满足: (1) 状态为 RUNNING (2) 属于此 wq
         * (3) 是 worker 当前正在执行的那个 work
         * (4) 调用者是 worker 线程自身。
         * 外部线程或跨 work 的调度仍返回 -EBUSY。
         */
        if (!(work->state == MK_WORK_STATE_RUNNING &&
              work->wq == wq &&
              wq->current_work == work &&
              mk_thread_get_current() == wq->worker))
        {
            ret = -EBUSY;
            goto out;
        }
        /* 自调度：继续执行提交逻辑 */
    }

    work->state = WORK_STATE_PENDING;
    work->wq = wq;
    pending_list_add_sorted(&wq->pending_list, work);
    wq->submit_seq++;

    need_sched = mk_wake_up(&wq->worker_wq);

out:
    mk_cpulock_set(status);

    if (need_sched)
    {
        if (from_isr)
            mk_thread_schedule_defer();
        else
            mk_thread_schedule();
    }

    return ret;
}

int mk_schedule_work(mk_workqueue_t *wq, mk_work_item_t *work)
{
    return schedule_work_inner(wq, work, FALSE);
}

int mk_schedule_work_from_isr(mk_workqueue_t *wq, mk_work_item_t *work)
{
    return schedule_work_inner(wq, work, TRUE);
}

/* ================================================================
 * mk_schedule_delayed_work / mk_schedule_delayed_work_from_isr
 *
 * 延迟工作仅启动定时器，不触发上下文切换，天然 ISR 安全。
 * 两个 API 实现完全相同，from_isr 版本为 API 对称性提供。
 * ================================================================ */

static int schedule_delayed_work_inner(mk_workqueue_t *wq, mk_work_item_t *work,
                                       uint64_t delay_ns)
{
    mword_t status;
    int ret = 0;

    status = mk_cpulock_lock();

    if (wq->destroyed)
    {
        ret = -EIDRM;
        goto out;
    }

    if (work->state != MK_WORK_STATE_IDLE)
    {
        /*
         * 允许回调内自调度：同一 work item 的回调可通过
         * mk_schedule_delayed_work 延迟重新提交自身。
         * 检查条件同 schedule_work_inner。
         */
        if (!(work->state == MK_WORK_STATE_RUNNING &&
              work->wq == wq &&
              wq->current_work == work &&
              mk_thread_get_current() == wq->worker))
        {
            ret = -EBUSY;
            goto out;
        }
        /* 自调度：继续执行提交逻辑 */
    }

    work->state = WORK_STATE_DELAYED;
    work->wq = wq;
    mk_slist_add(&wq->delayed_list, &work->node);
    wq->submit_seq++;

    mk_timer_start(&work->delay_timer, delay_ns);

out:
    mk_cpulock_set(status);
    return ret;
}

int mk_schedule_delayed_work(mk_workqueue_t *wq, mk_work_item_t *work, umword_t delay_ticks)
{
    return schedule_delayed_work_inner(wq, work, mk_time_ticks_to_ns(delay_ticks));
}

int mk_schedule_delayed_work_ns(mk_workqueue_t *wq, mk_work_item_t *work, uint64_t delay_ns)
{
    return schedule_delayed_work_inner(wq, work, delay_ns);
}

int mk_schedule_delayed_work_from_isr(mk_workqueue_t *wq, mk_work_item_t *work,
                                   umword_t delay_ticks)
{
    return schedule_delayed_work_inner(wq, work, mk_time_ticks_to_ns(delay_ticks));
}

int mk_schedule_delayed_work_from_isr_ns(mk_workqueue_t *wq, mk_work_item_t *work,
                                      uint64_t delay_ns)
{
    return schedule_delayed_work_inner(wq, work, delay_ns);
}

/* ================================================================
 * mk_cancel_work — 取消待处理或延迟的工作项
 * ================================================================ */

int mk_cancel_work(mk_work_item_t *work)
{
    mword_t status;
    mk_workqueue_t *wq;
    int ret = 0;
    bool_t need_sched = FALSE;
    bool_t need_flush_wake = FALSE;

    status = mk_cpulock_lock();
    wq = work->wq;

    switch (work->state)
    {
    case MK_WORK_STATE_IDLE:
    case WORK_STATE_CANCELLED:
        ret = -EALREADY;
        break;

    case WORK_STATE_PENDING:
        mk_slist_del(&work->node);
        mk_slist_init(&work->node);
        work->state = MK_WORK_STATE_IDLE;
        work->wq = NULL;
        if (wq)
        {
            wq->complete_seq++;
            need_flush_wake = !mk_slist_is_empty(&wq->flush_wq.wait_list);
        }
        break;

    case WORK_STATE_DELAYED:
        mk_timer_stop(&work->delay_timer);
        mk_slist_del(&work->node);
        mk_slist_init(&work->node);
        work->state = MK_WORK_STATE_IDLE;
        work->wq = NULL;
        if (wq)
        {
            wq->complete_seq++;
            need_flush_wake = !mk_slist_is_empty(&wq->flush_wq.wait_list);
        }
        break;

    case MK_WORK_STATE_RUNNING:
        ret = -EBUSY;
        break;
    }

    mk_cpulock_set(status);

    if (need_flush_wake)
        need_sched |= mk_wake_up_all(&wq->flush_wq);

    if (need_sched) {
        mk_thread_schedule();
    }
    return ret;
}

/* ================================================================
 * mk_flush_workqueue — 等待所有已提交工作完成（溢出安全）
 * ================================================================ */

void mk_flush_workqueue(mk_workqueue_t *wq)
{
    mword_t status;
    size_t target;

    status = mk_cpulock_lock();

    target = wq->submit_seq;

    /*
     * 使用 seq_not_reached 进行回绕安全比较。
     * 当 complete_seq 追上 target 时返回。
     */
    while (seq_not_reached(wq->complete_seq, target))
    {
        mk_thread_t *cur = mk_thread_get_current();
        cur->blocking_wq = &wq->flush_wq;
        mk_slist_add_append(&wq->flush_wq.wait_list, &cur->wait_node);
        mk_schedule_timeout(MK_WAIT_FOREVER);

        if (cur->blocking_wq == &wq->flush_wq)
        {
            mk_slist_del(&cur->wait_node);
            mk_slist_init(&cur->wait_node);
            cur->blocking_wq = NULL;
        }
    }

    mk_cpulock_set(status);
}

/* ================================================================
 * do_destroy_cleanup — 销毁/反初始化的公共清理逻辑
 * ================================================================ */

static void do_destroy_cleanup(mk_workqueue_t *wq)
{
    mword_t status;
    bool_t need_sched = FALSE;

    status = mk_cpulock_lock();

    wq->destroyed = TRUE;

    /* 取消所有待处理工作 */
    while (!mk_slist_is_empty(&wq->pending_list))
    {
        mk_slist_head_t *first = mk_slist_first(&wq->pending_list);
        mk_work_item_t *work = container_of(first, mk_work_item_t, node);

        mk_slist_del(&work->node);
        mk_slist_init(&work->node);
        work->state = WORK_STATE_CANCELLED;
        work->wq = NULL;
        wq->complete_seq++;
    }

    /* 取消所有延迟工作 */
    while (!mk_slist_is_empty(&wq->delayed_list))
    {
        mk_slist_head_t *first = mk_slist_first(&wq->delayed_list);
        mk_work_item_t *work = container_of(first, mk_work_item_t, node);

        mk_timer_stop(&work->delay_timer);
        mk_slist_del(&work->node);
        mk_slist_init(&work->node);
        work->state = WORK_STATE_CANCELLED;
        work->wq = NULL;
        wq->complete_seq++;
    }

    need_sched |= mk_wake_up(&wq->worker_wq);
    need_sched |= mk_wake_up_all(&wq->flush_wq);

    /* 等待 worker 线程退出 */
    {
        mk_thread_t *cur = mk_thread_get_current();
        while (!wq->worker_exited)
        {
            cur->blocking_wq = &wq->flush_wq;
            mk_slist_add_append(&wq->flush_wq.wait_list, &cur->wait_node);
            mk_schedule_timeout(MK_WAIT_FOREVER);

            if (cur->blocking_wq == &wq->flush_wq)
            {
                mk_slist_del(&cur->wait_node);
                mk_slist_init(&cur->wait_node);
                cur->blocking_wq = NULL;
            }
        }
    }

    mk_cpulock_set(status);
    if (need_sched) {
        mk_thread_schedule();
    }
}

void mk_workqueue_destroy(mk_workqueue_t *wq)
{
    do_destroy_cleanup(wq);
    mk_kobject_list_remove(&wq->kobj);
}

void mk_workqueue_deinit(mk_workqueue_t *wq)
{
    do_destroy_cleanup(wq);
    /* 静态 wq 不调用 mk_kobject_list_remove，内存由调用者管理 */
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_workqueue_create);
MK_EXPORT_SYMBOL(mk_workqueue_destroy);
MK_EXPORT_SYMBOL(mk_workqueue_init);
MK_EXPORT_SYMBOL(mk_workqueue_deinit);
MK_EXPORT_SYMBOL(mk_schedule_work);
MK_EXPORT_SYMBOL(mk_schedule_delayed_work);
MK_EXPORT_SYMBOL(mk_work_item_init);
