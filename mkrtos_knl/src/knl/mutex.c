/**
 * @file mutex.c
 * @author ATShining (1358745329@qq.com)
 * @brief 互斥锁实现 — 支持超时等待和优先级继承
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <mutex.h>
#include <thread.h>
#include <scheduler.h>
#include <cpulock.h>
#include <arch.h>
#include <kmem.h>
#include <err.h>
#include <printk.h>
#include <wait.h>
#include <time.h>

/* ================================================================
 * 内部辅助函数
 * ================================================================ */

/**
 * @brief 将线程按优先级降序插入等待队列（高优先级在前）
 *
 * 优先级数值越大 = 优先级越高，因此最大的在最前面。
 */
static void mutex_add_waiter_sorted(slist_head_t *head, thread_t *th)
{
    thread_t *entry;

    slist_foreach(entry, head, wait_node)
    {
        if (thread_get_prio(th) > thread_get_prio(entry))
        {
            /* th 优先级更高，插入到 entry 之前 */
            slist_add(entry->wait_node.prev, &th->wait_node);
            return;
        }
    }
    /* th 优先级最低，追加到末尾 */
    slist_add_append(head, &th->wait_node);
}

/**
 * @brief 优先级继承：如果等待者优先级高于持有者，提升持有者优先级
 */
static void mutex_boost_priority(thread_t *holder, thread_t *waiter)
{
    if (thread_get_prio(waiter) > thread_get_prio(holder))
    {
        /* 首次提升时保存原始优先级 */
        if (holder->original_prio == thread_get_prio(holder))
        {
            holder->original_prio = thread_get_prio(holder);
        }
        thread_change_prio(holder, thread_get_prio(waiter));
    }
}

/**
 * @brief 恢复持有者的原始优先级
 */
static void mutex_restore_priority(thread_t *holder)
{
    thread_change_prio(holder, holder->original_prio);
}

/* ================================================================
 * 公共 API
 * ================================================================ */

/**
 * @brief 初始化静态分配的互斥锁
 */
void mutex_init(mutex_t *mutex)
{
    kobject_init(&mutex->kobj, MUTEX_KOBJ_TYPE);
    mutex->holder = NULL;
    slist_init(&mutex->wait_list);
    mutex->saved_prio = 0;
    kobject_set_name(&mutex->kobj, "mtx");
}

/**
 * @brief 动态创建互斥锁
 */
static void mutex_release(kobject_t *kobj)
{
    mutex_t *mutex = container_of(kobj, mutex_t, kobj);
    kmem_free(mutex);
}

mutex_t *mutex_create(void)
{
    mutex_t *mutex = kmem_alloc(sizeof(mutex_t));
    if (!mutex)
    {
        return NULL;
    }
    mutex_init(mutex);
    mutex->kobj.release = mutex_release;
    kobject_list_add(&mutex->kobj);
    return mutex;
}

/**
 * @brief 锁定互斥锁的内部实现
 *
 * @param mutex     互斥锁
 * @param timeout_ms 超时毫秒数，0 = 永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EDEADLK 死锁
 */
static int mutex_lock_inner(mutex_t *mutex, umword_t timeout_ms)
{
    thread_t *cur = thread_get_current();
    mword_t status;

    status = cpulock_lock();

    /* 快速路径：互斥锁空闲 */
    if (mutex->holder == NULL)
    {
        mutex->holder = cur;
        mutex->saved_prio = thread_get_prio(cur);
        cur->original_prio = thread_get_prio(cur);
        cpulock_set(status);
        return 0;
    }

    /* 死锁检测：非递归锁，同一线程不能重复加锁 */
    if (mutex->holder == cur)
    {
        cpulock_set(status);
        return -EDEADLK;
    }

    /* 慢速路径：需要阻塞等待 */
    mutex_add_waiter_sorted(&mutex->wait_list, cur);

    /* 优先级继承：提升持有者优先级 */
    mutex_boost_priority(mutex->holder, cur);

    /*
     * 通过 schedule_timeout 阻塞当前线程。
     * timeout_ms == 0 时永久等待，仅能被 mutex_unlock 唤醒。
     */
    {
        umword_t ticks = time_ms_to_ticks(timeout_ms);
        schedule_timeout(ticks);
    }

    /*
     * 被唤醒后继续执行。中断仍处于外层 cpulock_lock 的保护下，
     * 可以安全地检查 mutex->holder 判断唤醒原因：
     * - unlock 路径将 mutex->holder 设为当前线程
     * - 超时路径不会
     */

    if (mutex->holder == cur)
    {
        /* 被 unlock 成功唤醒，已获得互斥锁（已从 wait_list 移除） */
        cpulock_set(status);
        return 0;
    }

    /* 超时唤醒：从等待队列中移除自身 */
    slist_del(&cur->wait_node);
    slist_init(&cur->wait_node);

    cpulock_set(status);
    return -ETIMEDOUT;
}

/**
 * @brief 锁定互斥锁 (永久等待)
 */
int mutex_lock(mutex_t *mutex)
{
    return mutex_lock_inner(mutex, 0);
}

/**
 * @brief 带超时的锁定互斥锁
 */
int mutex_lock_timeout(mutex_t *mutex, umword_t timeout_ms)
{
    return mutex_lock_inner(mutex, timeout_ms);
}

/**
 * @brief 尝试锁定互斥锁 (非阻塞)
 */
int mutex_trylock(mutex_t *mutex)
{
    thread_t *cur = thread_get_current();
    mword_t status;
    int ret;

    status = cpulock_lock();

    if (mutex->holder == NULL)
    {
        mutex->holder = cur;
        mutex->saved_prio = thread_get_prio(cur);
        cur->original_prio = thread_get_prio(cur);
        ret = 0;
    }
    else
    {
        ret = -EBUSY;
    }

    cpulock_set(status);
    return ret;
}

/**
 * @brief 解锁互斥锁
 *
 * 如果等待队列不为空，将互斥锁转交给最高优先级等待者。
 * 恢复当前持有者的原始优先级（优先级继承回退）。
 */
int mutex_unlock(mutex_t *mutex)
{
    thread_t *cur = thread_get_current();
    thread_t *waiter;
    slist_head_t *first;
    mword_t status;
    bool_t need_resched = FALSE;

    status = cpulock_lock();

    /* 权限检查：只有持有者才能解锁 */
    if (mutex->holder != cur)
    {
        cpulock_set(status);
        return -EPERM;
    }

    if (slist_is_empty(&mutex->wait_list))
    {
        /* 无等待者，直接释放 */
        mutex->holder = NULL;
        mutex_restore_priority(cur);
        cpulock_set(status);
        return 0;
    }

    /* 有等待者：将互斥锁转交给最高优先级等待者 */
    first = slist_first(&mutex->wait_list);
    waiter = container_of(first, thread_t, wait_node);

    /* 从等待队列中移除 */
    slist_del(&waiter->wait_node);
    slist_init(&waiter->wait_node);

    /* 清除等待者的超时定时器 */
    timer_stop(&waiter->sleep_timer);

    /* 转交互斥锁 */
    mutex->holder = waiter;
    mutex->saved_prio = thread_get_prio(waiter);

    /*
     * 重要：先恢复当前线程的优先级，再将等待者加入就绪队列。
     * 若先 scheduler_add 再恢复优先级，scheduler_add 时 cur
     * 仍处于 PI 提升状态 (sche.prio > 实际所在链表)，可能导致
     * scheduler_next 跨链表轮转计算出无效对象。
     */
    mutex_restore_priority(cur);

    thread_set_state(waiter, THREAD_READY);
    /* 将等待者加入就绪队列，scheduler_add 返回 1 表示需要重新调度 */
    need_resched = scheduler_add(&waiter->sche);

    /* 双重检查：等待者优先级是否高于当前线程 */
    if (!need_resched && thread_get_prio(waiter) > thread_get_prio(cur))
    {
        need_resched = TRUE;
    }

    cpulock_set(status);

    /* 触发重新调度 */
    if (need_resched)
    {
        thread_schedule();
    }

    return 0;
}

/**
 * @brief 销毁动态创建的互斥锁
 */
void mutex_destroy(mutex_t *mutex)
{
    thread_t *cur = thread_get_current();
    bool_t need_resched = FALSE;
    mword_t status;

    status = cpulock_lock();

    /* 如果有线程正在等待，唤醒所有等待者 */
    while (!slist_is_empty(&mutex->wait_list))
    {
        slist_head_t *first = slist_first(&mutex->wait_list);
        thread_t *waiter = container_of(first, thread_t, wait_node);

        slist_del(&waiter->wait_node);
        slist_init(&waiter->wait_node);
        timer_stop(&waiter->sleep_timer);
        thread_set_state(waiter, THREAD_READY);
        if (scheduler_add(&waiter->sche))
        {
            need_resched = TRUE;
        }
        if (!need_resched && thread_get_prio(waiter) > thread_get_prio(cur))
        {
            need_resched = TRUE;
        }
    }

    mutex->holder = NULL;
    cpulock_set(status);

    /*
     * 让出 CPU 使被唤醒的等待者有机会运行，
     * 确保它们在互斥锁内存被释放前安全退出。
     */
    if (need_resched)
    {
        thread_schedule();
    }

    /*
     * 从全局对象列表移除，kobject_list_remove 内部会递减引用计数，
     * 当计数归零时自动调用 mutex_release 释放内存。
     * 注意：仅对 mutex_create 创建的动态互斥锁有效，
     * mutex_init 初始化的静态互斥锁不应调用 mutex_destroy。
     */
    kobject_list_remove(&mutex->kobj);
}
