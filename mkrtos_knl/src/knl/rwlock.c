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
void mk_rwlock_init(mk_rwlock_t *rw)
{
    mk_kobject_init(&rw->kobj, MK_RWLOCK_KOBJ_TYPE);
    rw->readers = 0;
    rw->writing = FALSE;
    rw->writer = NULL;
    mk_slist_init(&rw->read_wait);
    mk_slist_init(&rw->write_wait);
    mk_kobject_set_name(&rw->kobj, "rwl");
}

/**
 * @brief 动态创建读写锁
 */
static bool_t rwlock_release(mk_kobject_t *kobj)
{
    mk_rwlock_t *rw = container_of(kobj, mk_rwlock_t, kobj);
    mk_kmem_free(rw);
    return FALSE;
}

mk_rwlock_t *mk_rwlock_create(void)
{
    mk_rwlock_t *rw = mk_kmem_alloc_named(sizeof(mk_rwlock_t), "rwl");
    if (!rw)
    {
        return NULL;
    }
    mk_rwlock_init(rw);
    rw->kobj.release = rwlock_release;
    mk_kobject_list_add(&rw->kobj);
    return rw;
}

/**
 * @brief 创建/打开命名读写锁（跨进程共享）
 */
mk_rwlock_t *mk_rwlock_create_named(const char *name, bool_t *existed)
{
    mk_kobject_t *existing;
    mk_rwlock_t *rw;

    if (!name)
        return NULL;

    /* 若同名 rwlock 已存在，直接返回 */
    existing = mk_sync_name_lookup(name, MK_RWLOCK_KOBJ_TYPE);
    if (existing)
    {
        if (existed)
            *existed = TRUE;
        return container_of(existing, mk_rwlock_t, kobj);
    }

    /* 创建新 rwlock */
    rw = mk_rwlock_create();
    if (!rw)
        return NULL;

    /* 注册名称 → kobject 映射 */
    if (mk_sync_name_register(name, &rw->kobj, MK_RWLOCK_KOBJ_TYPE) < 0)
    {
        mk_kobject_list_remove(&rw->kobj);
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
 * @param timeout_ns 超时纳秒数。0=不等待（trylock），MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-EBUSY 零超时无法获取，-ETIMEDOUT 超时，
 *         -EDEADLK 死锁，-EIDRM 已销毁
 */
static int rwlock_read_lock_inner(mk_rwlock_t *rw, uint64_t timeout_ns)
{
    mk_thread_t *cur = mk_thread_get_current();
    mword_t status;
    int64_t ret;
    int result;

    /* 死锁检测：写者不能重复获取读锁 */
    if (rw->writing && rw->writer == cur)
        return -EDEADLK;

    status = mk_cpulock_lock();

    /* 快速路径：无写者且无写者等待 → 立即获取读锁 */
    if (!rw->writing && mk_slist_is_empty(&rw->write_wait))
    {
        rw->readers++;
        mk_cpulock_set(status);
        return 0;
    }

    /* 检查哨兵：读写锁是否已被销毁 */
    if (rw->kobj.kobj_type != MK_RWLOCK_KOBJ_TYPE)
    {
        mk_cpulock_set(status);
        return -EIDRM;
    }

    /* 零超时快速路径：trylock 失败 */
    if (timeout_ns == 0)
    {
        mk_cpulock_set(status);
        return -EBUSY;
    }

    /*
     * 慢路径：增加引用计数，加入读等待队列，阻塞等待
     */
    mk_kobject_ref_inc(&rw->kobj);

    mk_wait_add_waiter_prio(&rw->read_wait, cur);

    /*
     * 保持 cpulock 进入 mk_schedule_timeout_ns（与 mutex_lock_inner 一致）。
     * mk_schedule_timeout_ns 内部会处理 cpulock 的保存/恢复，
     * 返回时 cpulock 仍被持有，可以安全检查 wait_node 状态。
     */
    ret = mk_schedule_timeout_ns(timeout_ns);

    /* ================================================================
     * 被唤醒后处理
     * ================================================================ */

    if (ret < 0)
    {
        /*
         * 异常唤醒路径：
         * - -ECANCELED: 线程被 force_wakeup（线程退出 / mk_rwlock_destroy）
         * - -EINTR:     线程被 signal_wakeup
         *
         * mk_rwlock_destroy 在 force_wakeup 前已将 kobj_type 设为
         * MK_BASE_KOBJ_TYPE，此处检测哨兵以区分「销毁唤醒」与「线程退出」。
         */
        mk_slist_del(&cur->wait_node);   /* no-op 若已自循环 */
        mk_slist_init(&cur->wait_node);

        mk_cpulock_set(status);
        if (rw->kobj.kobj_type != MK_RWLOCK_KOBJ_TYPE)
            result = -EIDRM;
        else
            result = (int)ret;
        goto out_release;
    }

    if (ret == 0)
    {
        /*
         * 超时唤醒：mk_schedule_timeout_ns 返回 0 表示超时到期。
         * 等待者仍在 read_wait 中，需要自行移除。
         */
        mk_slist_del(&cur->wait_node);
        mk_slist_init(&cur->wait_node);

        mk_cpulock_set(status);
        result = -ETIMEDOUT;
        goto out_release;
    }

    /*
     * ret > 0：被 unlock 正常唤醒（写者释放时唤醒所有读者）。
     * wait_node 已被 __thread_wakeup_common 从 read_wait 移除并自循环。
     * readers 已由解锁方递增。
     */
    mk_slist_init(&cur->wait_node);

    /* 安全检查：若读写锁在等待期间被销毁 */
    if (rw->kobj.kobj_type != MK_RWLOCK_KOBJ_TYPE)
    {
        mk_cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    mk_cpulock_set(status);
    result = 0;

out_release:
    mk_kobject_release_dec_and_check(&rw->kobj);
    return result;
}

int mk_rwlock_read_lock(mk_rwlock_t *rw)
{
    return rwlock_read_lock_inner(rw, MK_WAIT_FOREVER_NS);
}

int mk_rwlock_read_lock_timeout(mk_rwlock_t *rw, umword_t timeout_ms)
{
    if (timeout_ms == MK_WAIT_FOREVER)
        return rwlock_read_lock_inner(rw, MK_WAIT_FOREVER_NS);
    return rwlock_read_lock_inner(rw, MK_MS_TO_NS(timeout_ms));
}

int mk_rwlock_read_lock_timeout_ns(mk_rwlock_t *rw, uint64_t timeout_ns)
{
    return rwlock_read_lock_inner(rw, timeout_ns);
}

int mk_rwlock_read_trylock(mk_rwlock_t *rw)
{
    return rwlock_read_lock_inner(rw, 0);
}

/**
 * @brief 释放读锁
 */
int mk_rwlock_read_unlock(mk_rwlock_t *rw)
{
    mword_t status;
    bool_t need_resched = FALSE;

    status = mk_cpulock_lock();

    rw->readers--;

    /* 最后一个读者退出且有写者等待 → 唤醒最高优先级写者 */
    if (rw->readers == 0 && !mk_slist_is_empty(&rw->write_wait))
    {
        mk_thread_t *writer;
        bool_t resched_one;

        writer = mk_wait_wake_highest_prio(&rw->write_wait, &resched_one);
        if (writer)
        {
            rw->writing = TRUE;
            rw->writer = writer;
        }
        if (resched_one)
            need_resched = TRUE;
    }

    mk_cpulock_set(status);

    if (need_resched)
        mk_thread_schedule();

    return 0;
}

/**
 * @brief 释放读锁（ISR 安全版本）
 *
 * 与 mk_rwlock_read_unlock 功能相同，但当需要上下文切换时使用
 * mk_thread_schedule_defer() 延迟调度，可安全地在 ISR 上下文中调用。
 */
int mk_rwlock_read_unlock_from_isr(mk_rwlock_t *rw)
{
    mword_t status;
    bool_t need_resched = FALSE;

    status = mk_cpulock_lock();

    rw->readers--;

    if (rw->readers == 0 && !mk_slist_is_empty(&rw->write_wait))
    {
        mk_thread_t *writer;
        bool_t resched_one;

        writer = mk_wait_wake_highest_prio(&rw->write_wait, &resched_one);
        if (writer)
        {
            rw->writing = TRUE;
            rw->writer = writer;
        }
        if (resched_one)
            need_resched = TRUE;
    }

    mk_cpulock_set(status);

    if (need_resched)
        mk_thread_schedule_defer();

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
 * @param timeout_ns 超时纳秒数。0=不等待（trylock），MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-EBUSY 零超时无法获取，-ETIMEDOUT 超时，
 *         -EDEADLK 死锁，-EIDRM 已销毁
 */
static int rwlock_write_lock_inner(mk_rwlock_t *rw, uint64_t timeout_ns)
{
    mk_thread_t *cur = mk_thread_get_current();
    mword_t status;
    int64_t ret;
    int result;

    /* 死锁检测：不可重入写锁 */
    if (rw->writing && rw->writer == cur)
        return -EDEADLK;

    status = mk_cpulock_lock();

    /* 快速路径：无读者且无写者 → 立即获取写锁 */
    if (rw->readers == 0 && !rw->writing)
    {
        rw->writing = TRUE;
        rw->writer = cur;
        mk_cpulock_set(status);
        return 0;
    }

    /* 检查哨兵：读写锁是否已被销毁 */
    if (rw->kobj.kobj_type != MK_RWLOCK_KOBJ_TYPE)
    {
        mk_cpulock_set(status);
        return -EIDRM;
    }

    /* 零超时快速路径：trylock 失败 */
    if (timeout_ns == 0)
    {
        mk_cpulock_set(status);
        return -EBUSY;
    }

    /*
     * 慢路径：增加引用计数，加入写等待队列，阻塞等待
     */
    mk_kobject_ref_inc(&rw->kobj);

    mk_wait_add_waiter_prio(&rw->write_wait, cur);

    /*
     * 保持 cpulock 进入 mk_schedule_timeout_ns（与 mutex_lock_inner 一致）。
     * mk_schedule_timeout_ns 内部会处理 cpulock 的保存/恢复，
     * 返回时 cpulock 仍被持有，可以安全检查 wait_node 状态。
     */
    ret = mk_schedule_timeout_ns(timeout_ns);

    /* ================================================================
     * 被唤醒后处理
     * ================================================================ */

    if (ret < 0)
    {
        /*
         * 异常唤醒路径：
         * - -ECANCELED: 线程被 force_wakeup（线程退出 / mk_rwlock_destroy）
         * - -EINTR:     线程被 signal_wakeup
         *
         * mk_rwlock_destroy 在 force_wakeup 前已将 kobj_type 设为
         * MK_BASE_KOBJ_TYPE，此处检测哨兵以区分「销毁唤醒」与「线程退出」。
         */
        mk_slist_del(&cur->wait_node);   /* no-op 若已自循环 */
        mk_slist_init(&cur->wait_node);

        mk_cpulock_set(status);
        if (rw->kobj.kobj_type != MK_RWLOCK_KOBJ_TYPE)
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
        mk_slist_del(&cur->wait_node);
        mk_slist_init(&cur->wait_node);

        mk_cpulock_set(status);
        result = -ETIMEDOUT;
        goto out_release;
    }

    /*
     * ret > 0：被 unlock 正常唤醒。
     * wait_node 已被 __thread_wakeup_common 从 write_wait 移除并自循环。
     * writing 和 writer 已由解锁方设置。
     */
    mk_slist_init(&cur->wait_node);

    /* 检查读写锁是否在等待期间被销毁 */
    if (rw->kobj.kobj_type != MK_RWLOCK_KOBJ_TYPE)
    {
        mk_cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    mk_cpulock_set(status);
    result = 0;

out_release:
    mk_kobject_release_dec_and_check(&rw->kobj);
    return result;
}

int mk_rwlock_write_lock(mk_rwlock_t *rw)
{
    return rwlock_write_lock_inner(rw, MK_WAIT_FOREVER_NS);
}

int mk_rwlock_write_lock_timeout(mk_rwlock_t *rw, umword_t timeout_ms)
{
    if (timeout_ms == MK_WAIT_FOREVER)
        return rwlock_write_lock_inner(rw, MK_WAIT_FOREVER_NS);
    return rwlock_write_lock_inner(rw, MK_MS_TO_NS(timeout_ms));
}

int mk_rwlock_write_lock_timeout_ns(mk_rwlock_t *rw, uint64_t timeout_ns)
{
    return rwlock_write_lock_inner(rw, timeout_ns);
}

int mk_rwlock_write_trylock(mk_rwlock_t *rw)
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
int mk_rwlock_write_unlock(mk_rwlock_t *rw)
{
    mword_t status;
    bool_t need_resched = FALSE;

    status = mk_cpulock_lock();

    rw->writing = FALSE;
    rw->writer = NULL;

    if (!mk_slist_is_empty(&rw->write_wait))
    {
        /* 写者优先：唤醒一个等待的写者 */
        mk_thread_t *next_writer;
        bool_t resched_one;

        next_writer = mk_wait_wake_highest_prio(&rw->write_wait, &resched_one);
        if (next_writer)
        {
            rw->writing = TRUE;
            rw->writer = next_writer;
        }
        if (resched_one)
            need_resched = TRUE;
    }
    else if (!mk_slist_is_empty(&rw->read_wait))
    {
        /* 无写者等待 → 唤醒所有读者 */
        int woken = 0;

        while (!mk_slist_is_empty(&rw->read_wait))
        {
            bool_t resched_one;
            mk_wait_wake_highest_prio(&rw->read_wait, &resched_one);
            woken++;
            if (resched_one)
                need_resched = TRUE;
        }
        rw->readers += woken;
    }

    mk_cpulock_set(status);

    if (need_resched)
        mk_thread_schedule();

    return 0;
}

/**
 * @brief 释放写锁（ISR 安全版本）
 *
 * 与 mk_rwlock_write_unlock 功能相同，但当需要上下文切换时使用
 * mk_thread_schedule_defer() 延迟调度，可安全地在 ISR 上下文中调用。
 */
int mk_rwlock_write_unlock_from_isr(mk_rwlock_t *rw)
{
    mword_t status;
    bool_t need_resched = FALSE;

    status = mk_cpulock_lock();

    rw->writing = FALSE;
    rw->writer = NULL;

    if (!mk_slist_is_empty(&rw->write_wait))
    {
        mk_thread_t *next_writer;
        bool_t resched_one;

        next_writer = mk_wait_wake_highest_prio(&rw->write_wait, &resched_one);
        if (next_writer)
        {
            rw->writing = TRUE;
            rw->writer = next_writer;
        }
        if (resched_one)
            need_resched = TRUE;
    }
    else if (!mk_slist_is_empty(&rw->read_wait))
    {
        int woken = 0;

        while (!mk_slist_is_empty(&rw->read_wait))
        {
            bool_t resched_one;
            mk_wait_wake_highest_prio(&rw->read_wait, &resched_one);
            woken++;
            if (resched_one)
                need_resched = TRUE;
        }
        rw->readers += woken;
    }

    mk_cpulock_set(status);

    if (need_resched)
        mk_thread_schedule_defer();

    return 0;
}

/* ================================================================
 * 销毁
 * ================================================================ */

/**
 * @brief 销毁动态创建的读写锁
 *
 * 使用 mk_thread_force_wakeup 异常唤醒所有等待者，使它们从
 * mk_schedule_timeout_ns 返回 -ECANCELED，经由 ret < 0 错误路径
 * 检测 kobj_type 哨兵后返回 -EIDRM。
 *
 * 哨兵在唤醒前设置，保证被唤醒线程检查时已可见。
 */
void mk_rwlock_destroy(mk_rwlock_t *rw)
{
    bool_t need_resched = FALSE;
    mword_t status;
    mk_thread_t *th;
    int refs;

    status = mk_cpulock_lock();

    /*
     * 仅在最后一个 handle 被释放（handle_refs == 0）时标记对象。
     * 临时引用（如 mk_kobject_ref_inc 持有的线程引用）不影响此判断。
     */
    refs = mk_kobject_handle_ref_val(&rw->kobj);
    if (refs == 0)
    {
        /*
         * 先设置哨兵，使被强制唤醒的线程在 ret < 0 路径中能检测到
         * kobj_type 已变为 MK_BASE_KOBJ_TYPE 并返回 -EIDRM。
         */
        rw->kobj.kobj_type = MK_BASE_KOBJ_TYPE;

        /* 异常唤醒所有等待的读者 */
        while (!mk_slist_is_empty(&rw->read_wait))
        {
            th = container_of(mk_slist_first(&rw->read_wait), mk_thread_t, wait_node);
            if (mk_thread_force_wakeup(th))
                need_resched = TRUE;
        }

        /* 异常唤醒所有等待的写者 */
        while (!mk_slist_is_empty(&rw->write_wait))
        {
            th = container_of(mk_slist_first(&rw->write_wait), mk_thread_t, wait_node);
            if (mk_thread_force_wakeup(th))
                need_resched = TRUE;
        }

        mk_cpulock_set(status);

        /* 让出 CPU 使被唤醒的等待者有机会运行 */
        if (need_resched)
        {
            mk_thread_schedule();
        }
    }
    else
    {
        /*
         * 仍有其他 handle 引用此对象：不标记销毁，
         * 不唤醒等待者。底层对象保持正常运行。
         */
        mk_cpulock_set(status);
    }

    /* 从全局对象列表移除，引用计数归零时自动释放内存 */
    mk_kobject_list_remove(&rw->kobj);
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
int mk_rwlock_get_count(mk_rwlock_t *rw, int *readers, bool_t *writing,
                      mk_thread_t **writer)
{
    mword_t status;

    status = mk_cpulock_lock();

    if (readers)
        *readers = rw->readers;
    if (writing)
        *writing = rw->writing;
    if (writer)
        *writer = rw->writer;

    mk_cpulock_set(status);

    return 0;
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_rwlock_create);
MK_EXPORT_SYMBOL(mk_rwlock_read_lock);
MK_EXPORT_SYMBOL(mk_rwlock_read_unlock);
MK_EXPORT_SYMBOL(mk_rwlock_write_lock);
MK_EXPORT_SYMBOL(mk_rwlock_write_unlock);
MK_EXPORT_SYMBOL(mk_rwlock_destroy);
MK_EXPORT_SYMBOL(mk_rwlock_init);
