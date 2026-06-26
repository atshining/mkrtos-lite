/**
 * @file rwlock.c
 * @author ATShining (1358745329@qq.com)
 * @brief 读写锁实现 — 写者优先，支持超时等待和跨进程命名共享
 * @version 0.1
 * @date 2026-06-26
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <rwlock.h>
#include <sync_name.h>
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
 * 内部辅助
 * ================================================================ */

/* ================================================================
 * 公共 API
 * ================================================================ */

/**
 * @brief 初始化静态分配的读写锁
 */
void rwlock_init(rwlock_t *rw)
{
    kobject_init(&rw->kobj, RWLOCK_KOBJ_TYPE);
    rw->readers = 0;
    rw->writing = FALSE;
    rw->writer = NULL;
    slist_init(&rw->read_wait);
    slist_init(&rw->write_wait);
    kobject_set_name(&rw->kobj, "rwl");
}

/**
 * @brief 动态创建读写锁
 */
static bool_t rwlock_release(kobject_t *kobj)
{
    rwlock_t *rw = container_of(kobj, rwlock_t, kobj);
    kmem_free(rw);
    return FALSE;
}

rwlock_t *rwlock_create(void)
{
    rwlock_t *rw = kmem_alloc(sizeof(rwlock_t));
    if (!rw)
    {
        return NULL;
    }
    rwlock_init(rw);
    rw->kobj.release = rwlock_release;
    kobject_list_add(&rw->kobj);
    return rw;
}

/**
 * @brief 创建/打开命名读写锁（跨进程共享）
 */
rwlock_t *rwlock_create_named(const char *name, bool_t *existed)
{
    kobject_t *existing;
    rwlock_t *rw;

    if (!name)
        return NULL;

    /* 若同名 rwlock 已存在，直接返回 */
    existing = sync_name_lookup(name, RWLOCK_KOBJ_TYPE);
    if (existing)
    {
        if (existed)
            *existed = TRUE;
        return container_of(existing, rwlock_t, kobj);
    }

    /* 创建新 rwlock */
    rw = rwlock_create();
    if (!rw)
        return NULL;

    /* 注册名称 → kobject 映射 */
    if (sync_name_register(name, &rw->kobj, RWLOCK_KOBJ_TYPE) < 0)
    {
        kobject_list_remove(&rw->kobj);
        return NULL;
    }

    if (existed)
        *existed = FALSE;
    return rw;
}

/* ================================================================
 * 读锁实现
 * ================================================================ */

/**
 * @brief 读锁内部实现
 *
 * 写者优先策略：
 * 1. 若写者持有且是当前线程 → -EDEADLK（写者不能降级为读者）
 * 2. 若 writing==false 且 write_wait 为空 → 立即获取 (readers++)
 * 3. 否则加入 read_wait 阻塞等待
 *
 * @param rw         读写锁
 * @param timeout_ns 超时纳秒数。0=不等待（trylock），WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-EBUSY 零超时无法获取，-ETIMEDOUT 超时，
 *         -EDEADLK 死锁，-EIDRM 已销毁
 */
static int rwlock_read_lock_inner(rwlock_t *rw, uint64_t timeout_ns)
{
    thread_t *cur = thread_get_current();
    mword_t status;
    int64_t ret;
    int result;

    /* 死锁检测：写者不能重复获取读锁 */
    if (rw->writing && rw->writer == cur)
        return -EDEADLK;

    status = cpulock_lock();

    /* 快速路径：无写者且无写者等待 → 立即获取读锁 */
    if (!rw->writing && slist_is_empty(&rw->write_wait))
    {
        rw->readers++;
        cpulock_set(status);
        return 0;
    }

    /* 检查哨兵：读写锁是否已被销毁 */
    if (rw->kobj.kobj_type != RWLOCK_KOBJ_TYPE)
    {
        cpulock_set(status);
        return -EIDRM;
    }

    /* 零超时快速路径：trylock 失败 */
    if (timeout_ns == 0)
    {
        cpulock_set(status);
        return -EBUSY;
    }

    /*
     * 慢路径：增加引用计数，加入读等待队列，阻塞等待
     */
    kobject_ref_inc(&rw->kobj);

    wait_add_waiter_prio(&rw->read_wait, cur);

    /*
     * 保持 cpulock 进入 schedule_timeout_ns（与 mutex_lock_inner 一致）。
     * schedule_timeout_ns 内部会处理 cpulock 的保存/恢复，
     * 返回时 cpulock 仍被持有，可以安全检查 wait_node 状态。
     */
    ret = schedule_timeout_ns(timeout_ns);

    /* ================================================================
     * 被唤醒后处理
     * ================================================================ */

    if (ret < 0)
    {
        /*
         * 异常唤醒路径：
         * - -ECANCELED: 线程被 force_wakeup（线程退出 / rwlock_destroy）
         * - -EINTR:     线程被 signal_wakeup
         *
         * rwlock_destroy 在 force_wakeup 前已将 kobj_type 设为
         * BASE_KOBJ_TYPE，此处检测哨兵以区分「销毁唤醒」与「线程退出」。
         */
        slist_del(&cur->wait_node);   /* no-op 若已自循环 */
        slist_init(&cur->wait_node);

        cpulock_set(status);
        if (rw->kobj.kobj_type != RWLOCK_KOBJ_TYPE)
            result = -EIDRM;
        else
            result = (int)ret;
        goto out_release;
    }

    if (ret == 0)
    {
        /*
         * 超时唤醒：schedule_timeout_ns 返回 0 表示超时到期。
         * 等待者仍在 read_wait 中，需要自行移除。
         */
        slist_del(&cur->wait_node);
        slist_init(&cur->wait_node);

        cpulock_set(status);
        result = -ETIMEDOUT;
        goto out_release;
    }

    /*
     * ret > 0：被 unlock 正常唤醒（写者释放时唤醒所有读者）。
     * wait_node 已被 __thread_wakeup_common 从 read_wait 移除并自循环。
     * readers 已由解锁方递增。
     */
    slist_init(&cur->wait_node);

    /* 安全检查：若读写锁在等待期间被销毁 */
    if (rw->kobj.kobj_type != RWLOCK_KOBJ_TYPE)
    {
        cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    cpulock_set(status);
    result = 0;

out_release:
    kobject_release_dec_and_check(&rw->kobj);
    return result;
}

int rwlock_read_lock(rwlock_t *rw)
{
    return rwlock_read_lock_inner(rw, WAIT_FOREVER_NS);
}

int rwlock_read_lock_timeout(rwlock_t *rw, umword_t timeout_ms)
{
    if (timeout_ms == WAIT_FOREVER)
        return rwlock_read_lock_inner(rw, WAIT_FOREVER_NS);
    return rwlock_read_lock_inner(rw, MS_TO_NS(timeout_ms));
}

int rwlock_read_lock_timeout_ns(rwlock_t *rw, uint64_t timeout_ns)
{
    return rwlock_read_lock_inner(rw, timeout_ns);
}

int rwlock_read_trylock(rwlock_t *rw)
{
    return rwlock_read_lock_inner(rw, 0);
}

/**
 * @brief 释放读锁
 */
int rwlock_read_unlock(rwlock_t *rw)
{
    mword_t status;
    bool_t need_resched = FALSE;

    status = cpulock_lock();

    rw->readers--;

    /* 最后一个读者退出且有写者等待 → 唤醒最高优先级写者 */
    if (rw->readers == 0 && !slist_is_empty(&rw->write_wait))
    {
        thread_t *writer;
        bool_t resched_one;

        writer = wait_wake_highest_prio(&rw->write_wait, &resched_one);
        if (writer)
        {
            rw->writing = TRUE;
            rw->writer = writer;
        }
        if (resched_one)
            need_resched = TRUE;
    }

    cpulock_set(status);

    if (need_resched)
        thread_schedule();

    return 0;
}

/**
 * @brief 释放读锁（ISR 安全版本）
 *
 * 与 rwlock_read_unlock 功能相同，但当需要上下文切换时使用
 * thread_schedule_defer() 延迟调度，可安全地在 ISR 上下文中调用。
 */
int rwlock_read_unlock_from_isr(rwlock_t *rw)
{
    mword_t status;
    bool_t need_resched = FALSE;

    status = cpulock_lock();

    rw->readers--;

    if (rw->readers == 0 && !slist_is_empty(&rw->write_wait))
    {
        thread_t *writer;
        bool_t resched_one;

        writer = wait_wake_highest_prio(&rw->write_wait, &resched_one);
        if (writer)
        {
            rw->writing = TRUE;
            rw->writer = writer;
        }
        if (resched_one)
            need_resched = TRUE;
    }

    cpulock_set(status);

    if (need_resched)
        thread_schedule_defer();

    return 0;
}

/* ================================================================
 * 写锁实现
 * ================================================================ */

/**
 * @brief 写锁内部实现
 *
 * 1. 若当前线程已持有写锁 → -EDEADLK（不可重入）
 * 2. 若 readers==0 && writing==false → 立即获取
 * 3. 否则加入 write_wait 阻塞等待
 *
 * @param rw         读写锁
 * @param timeout_ns 超时纳秒数。0=不等待（trylock），WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-EBUSY 零超时无法获取，-ETIMEDOUT 超时，
 *         -EDEADLK 死锁，-EIDRM 已销毁
 */
static int rwlock_write_lock_inner(rwlock_t *rw, uint64_t timeout_ns)
{
    thread_t *cur = thread_get_current();
    mword_t status;
    int64_t ret;
    int result;

    /* 死锁检测：不可重入写锁 */
    if (rw->writing && rw->writer == cur)
        return -EDEADLK;

    status = cpulock_lock();

    /* 快速路径：无读者且无写者 → 立即获取写锁 */
    if (rw->readers == 0 && !rw->writing)
    {
        rw->writing = TRUE;
        rw->writer = cur;
        cpulock_set(status);
        return 0;
    }

    /* 检查哨兵：读写锁是否已被销毁 */
    if (rw->kobj.kobj_type != RWLOCK_KOBJ_TYPE)
    {
        cpulock_set(status);
        return -EIDRM;
    }

    /* 零超时快速路径：trylock 失败 */
    if (timeout_ns == 0)
    {
        cpulock_set(status);
        return -EBUSY;
    }

    /*
     * 慢路径：增加引用计数，加入写等待队列，阻塞等待
     */
    kobject_ref_inc(&rw->kobj);

    wait_add_waiter_prio(&rw->write_wait, cur);

    /*
     * 保持 cpulock 进入 schedule_timeout_ns（与 mutex_lock_inner 一致）。
     * schedule_timeout_ns 内部会处理 cpulock 的保存/恢复，
     * 返回时 cpulock 仍被持有，可以安全检查 wait_node 状态。
     */
    ret = schedule_timeout_ns(timeout_ns);

    /* ================================================================
     * 被唤醒后处理
     * ================================================================ */

    if (ret < 0)
    {
        /*
         * 异常唤醒路径：
         * - -ECANCELED: 线程被 force_wakeup（线程退出 / rwlock_destroy）
         * - -EINTR:     线程被 signal_wakeup
         *
         * rwlock_destroy 在 force_wakeup 前已将 kobj_type 设为
         * BASE_KOBJ_TYPE，此处检测哨兵以区分「销毁唤醒」与「线程退出」。
         */
        slist_del(&cur->wait_node);   /* no-op 若已自循环 */
        slist_init(&cur->wait_node);

        cpulock_set(status);
        if (rw->kobj.kobj_type != RWLOCK_KOBJ_TYPE)
            result = -EIDRM;
        else
            result = (int)ret;
        goto out_release;
    }

    if (ret == 0)
    {
        /*
         * 超时唤醒：自行从 write_wait 移除
         */
        slist_del(&cur->wait_node);
        slist_init(&cur->wait_node);

        cpulock_set(status);
        result = -ETIMEDOUT;
        goto out_release;
    }

    /*
     * ret > 0：被 unlock 正常唤醒。
     * wait_node 已被 __thread_wakeup_common 从 write_wait 移除并自循环。
     * writing 和 writer 已由解锁方设置。
     */
    slist_init(&cur->wait_node);

    /* 检查读写锁是否在等待期间被销毁 */
    if (rw->kobj.kobj_type != RWLOCK_KOBJ_TYPE)
    {
        cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    cpulock_set(status);
    result = 0;

out_release:
    kobject_release_dec_and_check(&rw->kobj);
    return result;
}

int rwlock_write_lock(rwlock_t *rw)
{
    return rwlock_write_lock_inner(rw, WAIT_FOREVER_NS);
}

int rwlock_write_lock_timeout(rwlock_t *rw, umword_t timeout_ms)
{
    if (timeout_ms == WAIT_FOREVER)
        return rwlock_write_lock_inner(rw, WAIT_FOREVER_NS);
    return rwlock_write_lock_inner(rw, MS_TO_NS(timeout_ms));
}

int rwlock_write_lock_timeout_ns(rwlock_t *rw, uint64_t timeout_ns)
{
    return rwlock_write_lock_inner(rw, timeout_ns);
}

int rwlock_write_trylock(rwlock_t *rw)
{
    return rwlock_write_lock_inner(rw, 0);
}

/**
 * @brief 释放写锁
 *
 * 写者优先策略：
 * 1. 若有写者等待 → 唤醒最高优先级写者
 * 2. 否则若有读者等待 → 唤醒所有读者
 */
int rwlock_write_unlock(rwlock_t *rw)
{
    mword_t status;
    bool_t need_resched = FALSE;

    status = cpulock_lock();

    rw->writing = FALSE;
    rw->writer = NULL;

    if (!slist_is_empty(&rw->write_wait))
    {
        /* 写者优先：唤醒一个等待的写者 */
        thread_t *next_writer;
        bool_t resched_one;

        next_writer = wait_wake_highest_prio(&rw->write_wait, &resched_one);
        if (next_writer)
        {
            rw->writing = TRUE;
            rw->writer = next_writer;
        }
        if (resched_one)
            need_resched = TRUE;
    }
    else if (!slist_is_empty(&rw->read_wait))
    {
        /* 无写者等待 → 唤醒所有读者 */
        int woken = 0;

        while (!slist_is_empty(&rw->read_wait))
        {
            bool_t resched_one;
            wait_wake_highest_prio(&rw->read_wait, &resched_one);
            woken++;
            if (resched_one)
                need_resched = TRUE;
        }
        rw->readers += woken;
    }

    cpulock_set(status);

    if (need_resched)
        thread_schedule();

    return 0;
}

/**
 * @brief 释放写锁（ISR 安全版本）
 *
 * 与 rwlock_write_unlock 功能相同，但当需要上下文切换时使用
 * thread_schedule_defer() 延迟调度，可安全地在 ISR 上下文中调用。
 */
int rwlock_write_unlock_from_isr(rwlock_t *rw)
{
    mword_t status;
    bool_t need_resched = FALSE;

    status = cpulock_lock();

    rw->writing = FALSE;
    rw->writer = NULL;

    if (!slist_is_empty(&rw->write_wait))
    {
        thread_t *next_writer;
        bool_t resched_one;

        next_writer = wait_wake_highest_prio(&rw->write_wait, &resched_one);
        if (next_writer)
        {
            rw->writing = TRUE;
            rw->writer = next_writer;
        }
        if (resched_one)
            need_resched = TRUE;
    }
    else if (!slist_is_empty(&rw->read_wait))
    {
        int woken = 0;

        while (!slist_is_empty(&rw->read_wait))
        {
            bool_t resched_one;
            wait_wake_highest_prio(&rw->read_wait, &resched_one);
            woken++;
            if (resched_one)
                need_resched = TRUE;
        }
        rw->readers += woken;
    }

    cpulock_set(status);

    if (need_resched)
        thread_schedule_defer();

    return 0;
}

/* ================================================================
 * 销毁
 * ================================================================ */

/**
 * @brief 销毁动态创建的读写锁
 *
 * 使用 thread_force_wakeup 异常唤醒所有等待者，使它们从
 * schedule_timeout_ns 返回 -ECANCELED，经由 ret < 0 错误路径
 * 检测 kobj_type 哨兵后返回 -EIDRM。
 *
 * 哨兵在唤醒前设置，保证被唤醒线程检查时已可见。
 */
void rwlock_destroy(rwlock_t *rw)
{
    bool_t need_resched = FALSE;
    mword_t status;
    thread_t *th;

    status = cpulock_lock();

    /*
     * 先设置哨兵，使被强制唤醒的线程在 ret < 0 路径中能检测到
     * kobj_type 已变为 BASE_KOBJ_TYPE 并返回 -EIDRM。
     */
    rw->kobj.kobj_type = BASE_KOBJ_TYPE;

    /* 异常唤醒所有等待的读者 */
    while (!slist_is_empty(&rw->read_wait))
    {
        th = container_of(slist_first(&rw->read_wait), thread_t, wait_node);
        if (thread_force_wakeup(th))
            need_resched = TRUE;
    }

    /* 异常唤醒所有等待的写者 */
    while (!slist_is_empty(&rw->write_wait))
    {
        th = container_of(slist_first(&rw->write_wait), thread_t, wait_node);
        if (thread_force_wakeup(th))
            need_resched = TRUE;
    }

    cpulock_set(status);

    /* 让出 CPU 使被唤醒的等待者有机会运行 */
    if (need_resched)
    {
        thread_schedule();
    }

    /* 从全局对象列表移除，引用计数归零时自动释放内存 */
    kobject_list_remove(&rw->kobj);
}

/* ================================================================
 * 状态查询
 * ================================================================ */

/**
 * @brief 查询读写锁当前状态
 *
 * 在 cpulock 保护下原子性地读取 readers 计数和 writing 标志。
 *
 * @param rw      读写锁
 * @param readers 输出：当前读者数量 (可为 NULL)
 * @param writing 输出：写者是否活跃 (可为 NULL)
 * @param writer  输出：当前写者线程 (可为 NULL)
 * @return 0 成功
 */
int rwlock_get_count(rwlock_t *rw, int *readers, bool_t *writing,
                      thread_t **writer)
{
    mword_t status;

    status = cpulock_lock();

    if (readers)
        *readers = rw->readers;
    if (writing)
        *writing = rw->writing;
    if (writer)
        *writer = rw->writer;

    cpulock_set(status);

    return 0;
}
