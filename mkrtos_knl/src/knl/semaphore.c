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
 * 公共 API
 * ================================================================ */

/**
 * @brief 初始化静态分配的信号量
 */
void mk_sem_init(mk_semaphore_t *sem, int initial_count, int max_count)
{
    mk_kobject_init(&sem->kobj, MK_SEMAPHORE_KOBJ_TYPE);
    sem->count = initial_count;
    sem->max_count = max_count;
    mk_slist_init(&sem->wait_list);
    mk_kobject_set_name(&sem->kobj, "sem");
}

/**
 * @brief 动态创建信号量
 */
static bool_t sem_release(mk_kobject_t *kobj)
{
    mk_semaphore_t *sem = container_of(kobj, mk_semaphore_t, kobj);
    mk_kmem_free(sem);
    return FALSE;
}

mk_semaphore_t *mk_sem_create(int initial_count, int max_count)
{
    mk_semaphore_t *sem = mk_kmem_alloc_named(sizeof(mk_semaphore_t), "sem");
    if (!sem)
    {
        return NULL;
    }
    mk_sem_init(sem, initial_count, max_count);
    sem->kobj.release = sem_release;
    mk_kobject_list_add(&sem->kobj);
    return sem;
}

/**
 * @brief 创建/打开命名信号量（跨进程共享）
 */
mk_semaphore_t *mk_sem_create_named(const char *name, int initial_count, int max_count,
                               bool_t *existed)
{
    mk_kobject_t *existing;
    mk_semaphore_t *sem;

    if (!name)
        return NULL;

    /* 若同名 semaphore 已存在，直接返回 */
    existing = mk_sync_name_lookup(name, MK_SEMAPHORE_KOBJ_TYPE);
    if (existing)
    {
        if (existed)
            *existed = TRUE;
        return container_of(existing, mk_semaphore_t, kobj);
    }

    /* 创建新 semaphore */
    sem = mk_sem_create(initial_count, max_count);
    if (!sem)
        return NULL;

    /* 注册名称 → kobject 映射 */
    if (mk_sync_name_register(name, &sem->kobj, MK_SEMAPHORE_KOBJ_TYPE) < 0)
    {
        /* 注册失败：销毁对象 */
        mk_kobject_list_remove(&sem->kobj);
        return NULL;
    }

    if (existed)
        *existed = FALSE;
    return sem;
}

/**
 * @brief P 操作的内部实现
 *
 * @param sem        信号量
 * @param timeout_ns 超时纳秒数。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-ETIMEDOUT 超时
 */
static int sem_wait_inner(mk_semaphore_t *sem, uint64_t timeout_ns)
{
    mk_thread_t *cur = mk_thread_get_current();
    mword_t status;
    int result;

    status = mk_cpulock_lock();

    /* 快速路径：有可用资源 */
    if (sem->count > 0)
    {
        sem->count--;
        mk_cpulock_set(status);
        return 0;
    }

    /* 非阻塞：资源不足，立即返回 */
    if (timeout_ns == 0)
    {
        mk_cpulock_set(status);
        return -ETIMEDOUT;
    }

    /* 慢速路径：资源不足，需要阻塞等待 */

    /*
     * 增加引用计数防止等待期间信号量被 mk_sem_destroy 释放内存。
     * 与 condvar/rwlock/mutex 保持一致。
     */
    mk_kobject_ref_inc(&sem->kobj);

    mk_wait_add_waiter_prio(&sem->wait_list, cur);

    {
        int64_t __ret = mk_schedule_timeout_ns(timeout_ns);

        /*
         * 异常唤醒：检测哨兵以区分「销毁唤醒」与「线程退出」。
         * 与 rwlock/condvar 的 kobj_type 哨兵模式一致。
         */
        if (__ret < 0)
        {
            mk_slist_del(&cur->wait_node);
            mk_slist_init(&cur->wait_node);
            mk_cpulock_set(status);
            if (sem->count < 0)
                result = -EIDRM;
            else
                result = (int)__ret;
            goto out_release;
        }
    }

    /*
     * 被唤醒后继续执行。中断仍处于外层 mk_cpulock_lock 的保护下，
     * 可以安全地检查 sem->count 判断唤醒原因：
     * - mk_sem_post 先 count++ 再唤醒等待者 → count > 0
     * - 超时路径不会修改 count → count == 0
     */

    if (sem->count > 0)
    {
        /* 有可用资源：被 post 唤醒（或超时期间恰好有 post 到达） */
        sem->count--;
        mk_slist_del(&cur->wait_node);
        mk_slist_init(&cur->wait_node);

        mk_cpulock_set(status);
        result = 0;
        goto out_release;
    }

    if (sem->count < 0)
    {
        /*
         * 信号量已被 mk_sem_destroy 销毁：count 被设为负值作为哨兵。
         * 等待者已被 mk_sem_destroy 从 wait_list 移除，直接返回 -EIDRM。
         */
        mk_cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    /* 超时唤醒：从等待队列中移除自身 */
    mk_slist_del(&cur->wait_node);
    mk_slist_init(&cur->wait_node);

    mk_cpulock_set(status);
    result = -ETIMEDOUT;

out_release:
    mk_kobject_release_dec_and_check(&sem->kobj);
    return result;
}

/**
 * @brief P 操作 — 等待信号量 (永久等待)
 */
int mk_sem_wait(mk_semaphore_t *sem)
{
    return sem_wait_inner(sem, MK_WAIT_FOREVER_NS);
}

/**
 * @brief P 操作 — 等待信号量，带毫秒超时
 *
 * @param timeout_ms 超时毫秒数。0=不等待，MK_WAIT_FOREVER=永久等待
 */
int mk_sem_wait_timeout(mk_semaphore_t *sem, umword_t timeout_ms)
{
    if (timeout_ms == MK_WAIT_FOREVER)
        return sem_wait_inner(sem, MK_WAIT_FOREVER_NS);
    return sem_wait_inner(sem, MK_MS_TO_NS(timeout_ms));
}

/**
 * @brief P 操作 — 等待信号量，带纳秒超时
 *
 * @param timeout_ns 超时纳秒数。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 */
int mk_sem_wait_timeout_ns(mk_semaphore_t *sem, uint64_t timeout_ns)
{
    return sem_wait_inner(sem, timeout_ns);
}

/**
 * @brief P 操作 — 尝试等待信号量 (非阻塞)
 */
int mk_sem_trywait(mk_semaphore_t *sem)
{
    mword_t status;
    int ret;

    status = mk_cpulock_lock();

    if (sem->count > 0)
    {
        sem->count--;
        ret = 0;
    }
    else
    {
        ret = -EAGAIN;
    }

    mk_cpulock_set(status);
    return ret;
}

/**
 * @brief V 操作内部实现 — 公共逻辑
 *
 * 完成计数递增和等待者唤醒，通过 @p need_resched 返回是否需要调度。
 * 调用者负责根据上下文选择 mk_thread_schedule() 或 mk_thread_schedule_defer()。
 *
 * @return 0 成功，-EOVERFLOW 已达最大计数
 */
static int sem_post_inner(mk_semaphore_t *sem, bool_t *need_resched)
{
    mword_t status;

    *need_resched = FALSE;
    status = mk_cpulock_lock();

    /* 检查是否已达最大计数（仅在无等待者时限制） */
    if (mk_slist_is_empty(&sem->wait_list) && sem->count >= sem->max_count)
    {
        mk_cpulock_set(status);
        return -EOVERFLOW;
    }

    /* 递增计数（表示释放一个资源） */
    sem->count++;

    if (mk_slist_is_empty(&sem->wait_list))
    {
        /* 无等待者：直接返回（count 已递增） */
        mk_cpulock_set(status);
        return 0;
    }

    /* 有等待者：唤醒最高优先级等待者 */
    mk_wait_wake_highest_prio(&sem->wait_list, need_resched);

    mk_cpulock_set(status);
    return 0;
}

/**
 * @brief V 操作 — 释放信号量（线程上下文）
 *
 * 递增计数。若等待队列非空，则唤醒最高优先级等待者。
 * 任意线程均可调用，无需持有信号量。
 *
 * 仅在线程上下文中安全调用，使用直接上下文切换。
 * ISR 中请使用 mk_sem_post_from_isr()。
 *
 * @return 0 成功，-EOVERFLOW 已达最大计数
 */
int mk_sem_post(mk_semaphore_t *sem)
{
    bool_t need_resched;
    int ret;

    ret = sem_post_inner(sem, &need_resched);

    if (need_resched)
    {
        mk_thread_schedule();
    }

    return ret;
}

/**
 * @brief V 操作 — 释放信号量（ISR 上下文）
 *
 * 与 mk_sem_post() 功能相同，但使用 PendSV 延迟上下文切换，
 * 可安全地在 ISR 上下文中调用。
 *
 * @return 0 成功，-EOVERFLOW 已达最大计数
 */
int mk_sem_post_from_isr(mk_semaphore_t *sem)
{
    bool_t need_resched;
    int ret;

    ret = sem_post_inner(sem, &need_resched);

    if (need_resched)
    {
        mk_thread_schedule_defer();
    }

    return ret;
}
/**
 * @brief 销毁动态创建的信号量
 */
void mk_sem_destroy(mk_semaphore_t *sem)
{
    bool_t need_resched = FALSE;
    mword_t status;
    mk_thread_t *th;
    int refs;

    status = mk_cpulock_lock();

    /*
     * 仅在最后一个 handle 被释放（handle_refs == 0）时标记对象
     * 为已销毁。若存在其他 handle（如命名信号量被多个进程打开），
     * 跳过哨兵设置和等待者唤醒——底层对象仍然有效。
     */
    refs = mk_kobject_handle_ref_val(&sem->kobj);
    if (refs == 0)
    {
        /* 强制唤醒所有等待者 */
        while (!mk_slist_is_empty(&sem->wait_list))
        {
            th = container_of(mk_slist_first(&sem->wait_list), mk_thread_t, wait_node);
            if (mk_thread_force_wakeup(th))
                need_resched |= TRUE;
        }

        /*
         * 设置 count 为负数作为哨兵，使被唤醒的等待者
         * 在 sem_wait_inner 中能检测到信号量已被销毁并返回 -EIDRM。
         */
        sem->count = -1;

        mk_cpulock_set(status);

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

    /*
     * 从全局对象列表移除，mk_kobject_list_remove 内部会递减引用计数，
     * 当计数归零时自动调用 sem_release 释放内存。
     * 注意：
     *  - 仅对 mk_sem_create 创建的动态信号量有效，
     *    mk_sem_init 初始化的静态信号量不应调用 mk_sem_destroy。
     *  - 调用者应确保销毁后不再有线程访问该信号量，
     *    否则可能发生 use-after-free。
     */
    mk_kobject_list_remove(&sem->kobj);
}

/**
 * @brief 查询当前计数值
 */
int mk_sem_get_count(mk_semaphore_t *sem)
{
    mword_t status;
    int c;

    status = mk_cpulock_lock();
    c = sem->count;
    mk_cpulock_set(status);

    return c;
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_sem_create);
MK_EXPORT_SYMBOL(mk_sem_wait);
MK_EXPORT_SYMBOL(mk_sem_post);
MK_EXPORT_SYMBOL(mk_sem_destroy);
MK_EXPORT_SYMBOL(mk_sem_trywait);
MK_EXPORT_SYMBOL(mk_sem_init);
