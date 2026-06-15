/**
 * @file semaphore.c
 * @author ATShining (1358745329@qq.com)
 * @brief 计数信号量实现 — 支持超时等待
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <semaphore.h>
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
static void sem_add_waiter_sorted(slist_head_t *head, thread_t *th)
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

/* ================================================================
 * 公共 API
 * ================================================================ */

/**
 * @brief 初始化静态分配的信号量
 */
void sem_init(semaphore_t *sem, int initial_count, int max_count)
{
    kobject_init(&sem->kobj, SEMAPHORE_KOBJ_TYPE);
    sem->count = initial_count;
    sem->max_count = max_count;
    slist_init(&sem->wait_list);
    kobject_set_name(&sem->kobj, "sem");
}

/**
 * @brief 动态创建信号量
 */
static void sem_release(kobject_t *kobj)
{
    semaphore_t *sem = container_of(kobj, semaphore_t, kobj);
    kmem_free(sem);
}

semaphore_t *sem_create(int initial_count, int max_count)
{
    semaphore_t *sem = kmem_alloc(sizeof(semaphore_t));
    if (!sem)
    {
        return NULL;
    }
    sem_init(sem, initial_count, max_count);
    sem->kobj.release = sem_release;
    kobject_list_add(&sem->kobj);
    return sem;
}

/**
 * @brief P 操作的内部实现
 *
 * @param sem        信号量
 * @param timeout_ms 超时毫秒数，0 = 永久等待
 * @return 0 成功，-ETIMEDOUT 超时
 */
static int sem_wait_inner(semaphore_t *sem, umword_t timeout_ms)
{
    thread_t *cur = thread_get_current();
    mword_t status;

    status = cpulock_lock();

    /* 快速路径：有可用资源 */
    if (sem->count > 0)
    {
        sem->count--;
        cpulock_set(status);
        return 0;
    }

    /* 慢速路径：资源不足，需要阻塞等待 */
    sem_add_waiter_sorted(&sem->wait_list, cur);

    /*
     * 通过 schedule_timeout 阻塞当前线程。
     * timeout_ms == 0 时永久等待，仅能被 sem_post 唤醒。
     */
    {
        umword_t ticks = time_ms_to_ticks(timeout_ms);
        schedule_timeout(ticks);
    }

    /*
     * 被唤醒后继续执行。中断仍处于外层 cpulock_lock 的保护下，
     * 可以安全地检查 sem->count 判断唤醒原因：
     * - sem_post 先 count++ 再唤醒等待者 → count > 0
     * - 超时路径不会修改 count → count == 0
     */

    if (sem->count > 0)
    {
        /* 有可用资源：被 post 唤醒（或超时期间恰好有 post 到达） */
        sem->count--;
        /*
         * 安全地从等待队列移除自身：
         * - 若 sem_post 已移除 → wait_node 为 self-looping → slist_del 是 no-op
         * - 若超时唤醒但刚好有 post → wait_node 仍在链表中 → 正常移除
         */
        slist_del(&cur->wait_node);
        slist_init(&cur->wait_node);

        cpulock_set(status);
        return 0;
    }

    if (sem->count < 0)
    {
        /*
         * 信号量已被 sem_destroy 销毁：count 被设为负值作为哨兵。
         * 等待者已被 sem_destroy 从 wait_list 移除，直接返回 -EIDRM。
         */
        cpulock_set(status);
        return -EIDRM;
    }

    /* 超时唤醒：从等待队列中移除自身 */
    slist_del(&cur->wait_node);
    slist_init(&cur->wait_node);

    cpulock_set(status);
    return -ETIMEDOUT;
}

/**
 * @brief P 操作 — 等待信号量 (永久等待)
 */
int sem_wait(semaphore_t *sem)
{
    return sem_wait_inner(sem, 0);
}

/**
 * @brief P 操作 — 等待信号量，带超时
 */
int sem_wait_timeout(semaphore_t *sem, umword_t timeout_ms)
{
    return sem_wait_inner(sem, timeout_ms);
}

/**
 * @brief P 操作 — 尝试等待信号量 (非阻塞)
 */
int sem_trywait(semaphore_t *sem)
{
    mword_t status;
    int ret;

    status = cpulock_lock();

    if (sem->count > 0)
    {
        sem->count--;
        ret = 0;
    }
    else
    {
        ret = -EAGAIN;
    }

    cpulock_set(status);
    return ret;
}

/**
 * @brief V 操作内部实现 — 公共逻辑
 *
 * 完成计数递增和等待者唤醒，通过 @p need_resched 返回是否需要调度。
 * 调用者负责根据上下文选择 thread_schedule() 或 thread_schedule_defer()。
 *
 * @return 0 成功，-EOVERFLOW 已达最大计数
 */
static int sem_post_inner(semaphore_t *sem, bool_t *need_resched)
{
    thread_t *cur = thread_get_current();
    thread_t *waiter;
    slist_head_t *first;
    mword_t status;

    *need_resched = FALSE;
    status = cpulock_lock();

    /* 检查是否已达最大计数（仅在无等待者时限制） */
    if (slist_is_empty(&sem->wait_list) && sem->count >= sem->max_count)
    {
        cpulock_set(status);
        return -EOVERFLOW;
    }

    /* 递增计数（表示释放一个资源） */
    sem->count++;

    if (slist_is_empty(&sem->wait_list))
    {
        /* 无等待者：直接返回（count 已递增） */
        cpulock_set(status);
        return 0;
    }

    /* 有等待者：唤醒最高优先级等待者 */
    first = slist_first(&sem->wait_list);
    waiter = container_of(first, thread_t, wait_node);

    /* 从等待队列中移除 */
    slist_del(&waiter->wait_node);
    slist_init(&waiter->wait_node);

    /* 清除等待者的超时定时器 */
    timer_stop(&waiter->sleep_timer);

    thread_set_state(waiter, THREAD_READY);
    /* 将等待者加入就绪队列，scheduler_add 返回 1 表示需要重新调度 */
    *need_resched = scheduler_add(&waiter->sche);

    /* 双重检查：等待者优先级是否高于当前线程 */
    if (!*need_resched && thread_get_prio(waiter) > thread_get_prio(cur))
    {
        *need_resched = TRUE;
    }

    cpulock_set(status);
    return 0;
}

/**
 * @brief V 操作 — 释放信号量（线程上下文）
 *
 * 递增计数。若等待队列非空，则唤醒最高优先级等待者。
 * 任意线程均可调用，无需持有信号量。
 *
 * 仅在线程上下文中安全调用，使用直接上下文切换。
 * ISR 中请使用 sem_post_from_isr()。
 *
 * @return 0 成功，-EOVERFLOW 已达最大计数
 */
int sem_post(semaphore_t *sem)
{
    bool_t need_resched;
    int ret;

    ret = sem_post_inner(sem, &need_resched);

    if (need_resched)
    {
        thread_schedule();
    }

    return ret;
}

/**
 * @brief V 操作 — 释放信号量（ISR 上下文）
 *
 * 与 sem_post() 功能相同，但使用 PendSV 延迟上下文切换，
 * 可安全地在 ISR 上下文中调用。
 *
 * @return 0 成功，-EOVERFLOW 已达最大计数
 */
int sem_post_from_isr(semaphore_t *sem)
{
    bool_t need_resched;
    int ret;

    ret = sem_post_inner(sem, &need_resched);

    if (need_resched)
    {
        thread_schedule_defer();
    }

    return ret;
}

/**
 * @brief 销毁动态创建的信号量
 */
void sem_destroy(semaphore_t *sem)
{
    thread_t *cur = thread_get_current();
    bool_t need_resched = FALSE;
    mword_t status;

    status = cpulock_lock();

    /* 如果有线程正在等待，唤醒所有等待者 */
    while (!slist_is_empty(&sem->wait_list))
    {
        slist_head_t *first = slist_first(&sem->wait_list);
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

    /*
     * 设置 count 为负数作为哨兵，使被唤醒的等待者
     * 在 sem_wait_inner 中能检测到信号量已被销毁并返回 -EIDRM。
     */
    sem->count = -1;
    cpulock_set(status);

    /*
     * 让出 CPU 使被唤醒的等待者有机会运行，
     * 确保它们在信号量内存被释放前安全退出。
     */
    if (need_resched)
    {
        thread_schedule();
    }

    /*
     * 从全局对象列表移除，kobject_list_remove 内部会递减引用计数，
     * 当计数归零时自动调用 sem_release 释放内存。
     * 注意：
     *  - 仅对 sem_create 创建的动态信号量有效，
     *    sem_init 初始化的静态信号量不应调用 sem_destroy。
     *  - 调用者应确保销毁后不再有线程访问该信号量，
     *    否则可能发生 use-after-free。
     */
    kobject_list_remove(&sem->kobj);
}

/**
 * @brief 查询当前计数值
 */
int sem_get_count(semaphore_t *sem)
{
    mword_t status;
    int c;

    status = cpulock_lock();
    c = sem->count;
    cpulock_set(status);

    return c;
}
