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
#include <sync_name.h>
#include <thread.h>
#include <task.h>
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
static void mutex_add_waiter_sorted(mk_slist_head_t *head, mk_thread_t *th)
{
    mk_thread_t *entry;

    mk_slist_foreach(entry, head, wait_node)
    {
        if (mk_thread_get_prio(th) > mk_thread_get_prio(entry))
        {
            /* th 优先级更高，插入到 entry 之前 */
            mk_slist_add(entry->wait_node.prev, &th->wait_node);
            return;
        }
    }
    /* th 优先级最低，追加到末尾 */
    mk_slist_add_append(head, &th->wait_node);
}

/**
 * @brief 优先级继承：如果等待者优先级高于持有者，提升持有者优先级
 */
static void mutex_boost_priority(mk_thread_t *holder, mk_thread_t *waiter)
{
    if (mk_thread_get_prio(waiter) > mk_thread_get_prio(holder))
    {
        /* 首次提升时保存原始优先级 */
        if (holder->original_prio == mk_thread_get_prio(holder))
        {
            holder->original_prio = mk_thread_get_prio(holder);
        }
        mk_thread_change_prio(holder, mk_thread_get_prio(waiter));
    }
}

/**
 * @brief 恢复持有者的原始优先级
 */
static void mutex_restore_priority(mk_thread_t *holder)
{
    mk_thread_change_prio(holder, holder->original_prio);
}

/**
 * @brief 等待者退出后降级持有者优先级
 *
 * 扫描剩余等待者，将 holder 优先级设为 max(holder->original_prio, 最高剩余等待者优先级)。
 * 若等待队列为空，等同于 mutex_restore_priority。
 *
 * 必须在 cpulock 保护下调用。
 */
static void mutex_demote_priority(mk_mutex_t *mutex, mk_thread_t *holder)
{
    if (!holder)
        return;

    mk_thread_t *entry;
    int max_prio = holder->original_prio;

    mk_slist_foreach(entry, &mutex->wait_list, wait_node)
    {
        if (mk_thread_get_prio(entry) > max_prio)
        {
            max_prio = mk_thread_get_prio(entry);
        }
    }

    if (max_prio != mk_thread_get_prio(holder))
    {
        mk_thread_change_prio(holder, max_prio);
    }
}

/* ================================================================
 * 公共 API
 * ================================================================ */

/**
 * @brief 初始化静态分配的互斥锁（默认 NORMAL 类型）
 */
void mk_mutex_init(mk_mutex_t *mutex)
{
    mk_mutex_init_typed(mutex, MK_MUTEX_NORMAL);
}

/**
 * @brief 初始化静态分配的指定类型互斥锁
 */
void mk_mutex_init_typed(mk_mutex_t *mutex, int type)
{
    mk_kobject_init(&mutex->kobj, MK_MUTEX_KOBJ_TYPE);
    mutex->holder = NULL;
    mk_slist_init(&mutex->wait_list);
    mutex->saved_prio = 0;
    mutex->lock_count = 0;
    mutex->type = type;
    mk_kobject_set_name(&mutex->kobj, "mtx");
}

/**
 * @brief 动态创建互斥锁
 */
static bool_t mutex_release(mk_kobject_t *kobj)
{
    mk_mutex_t *mutex = container_of(kobj, mk_mutex_t, kobj);
    mk_kmem_free(mutex);
    return FALSE;
}

mk_mutex_t *mk_mutex_create(void)
{
    return mk_mutex_create_typed(MK_MUTEX_NORMAL);
}

mk_mutex_t *mk_mutex_create_typed(int type)
{
    mk_mutex_t *mutex = mk_kmem_alloc_named(sizeof(mk_mutex_t), "mtx");
    if (!mutex)
    {
        return NULL;
    }
    mk_mutex_init_typed(mutex, type);
    mutex->kobj.release = mutex_release;
    mk_kobject_list_add(&mutex->kobj);
    return mutex;
}

/**
 * @brief 创建/打开命名互斥锁（跨进程共享）
 */
mk_mutex_t *mk_mutex_create_named(const char *name, bool_t *existed)
{
    mk_kobject_t *existing;
    mk_mutex_t *mutex;

    if (!name)
        return NULL;

    /* 若同名 mutex 已存在，直接返回 */
    existing = mk_sync_name_lookup(name, MK_MUTEX_KOBJ_TYPE);
    if (existing)
    {
        if (existed)
            *existed = TRUE;
        return container_of(existing, mk_mutex_t, kobj);
    }

    /* 创建新 mutex */
    mutex = mk_mutex_create();
    if (!mutex)
        return NULL;

    /* 注册名称 → kobject 映射 */
    if (mk_sync_name_register(name, &mutex->kobj, MK_MUTEX_KOBJ_TYPE) < 0)
    {
        /* 注册失败：销毁对象 */
        mk_kobject_list_remove(&mutex->kobj);
        return NULL;
    }

    if (existed)
        *existed = FALSE;
    return mutex;
}

/**
 * @brief 锁定互斥锁的内部实现
 *
 * @param mutex      互斥锁
 * @param timeout_ns 超时纳秒数。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EDEADLK 死锁
 */
static int mutex_lock_inner(mk_mutex_t *mutex, uint64_t timeout_ns)
{
    mk_thread_t *cur = mk_thread_get_current();
    mword_t status;
    int result;

    status = mk_cpulock_lock();

    /* 检查互斥锁是否已被销毁（kobj_type 哨兵） */
    if (mutex->kobj.kobj_type != MK_MUTEX_KOBJ_TYPE)
    {
        mk_cpulock_set(status);
        return -EIDRM;
    }

    /* 快速路径：互斥锁空闲 */
    if (mutex->holder == NULL)
    {
        mutex->holder = cur;
        mutex->saved_prio = mk_thread_get_prio(cur);
        cur->original_prio = mk_thread_get_prio(cur);
        mutex->lock_count = 1;
        mk_cpulock_set(status);
        return 0;
    }

    /* 重入检测：根据锁类型处理 */
    if (mutex->holder == cur)
    {
        if (mutex->type == MK_MUTEX_RECURSIVE)
        {
            mutex->lock_count++;
            mk_cpulock_set(status);
            return 0;
        }
        /* NORMAL 和 ERRORCHECK: 重入 = 死锁 */
        mk_cpulock_set(status);
        return -EDEADLK;
    }

    /* 非阻塞：锁被持有且不是本线程，立即返回 */
    if (timeout_ns == 0)
    {
        mk_cpulock_set(status);
        return -ETIMEDOUT;
    }

    /* 慢速路径：需要阻塞等待 */

    /*
     * 增加引用计数防止等待期间互斥锁被 mk_mutex_destroy 释放内存。
     * 与 condvar/rwlock 保持一致。所有返回路径通过 goto out 释放引用。
     */
    mk_kobject_ref_inc(&mutex->kobj);

    mutex_add_waiter_sorted(&mutex->wait_list, cur);

    /* 优先级继承：提升持有者优先级 */
    mutex_boost_priority(mutex->holder, cur);

    {
        int64_t __ret = mk_schedule_timeout_ns(timeout_ns);

        /*
         * 异常唤醒：检测 kobj_type 哨兵以区分销毁唤醒。
         * 与 condvar/rwlock/semaphore 保持一致。
         */
        if (__ret < 0)
        {
            mk_slist_del(&cur->wait_node);
            mk_slist_init(&cur->wait_node);
            mutex_demote_priority(mutex, mutex->holder);
            mk_cpulock_set(status);
            if (mutex->kobj.kobj_type != MK_MUTEX_KOBJ_TYPE)
                result = -EIDRM;
            else
                result = (int)__ret;
            goto out_release;
        }
    }

    /*
     * 被唤醒后继续执行。中断仍处于外层 mk_cpulock_lock 的保护下，
     * 可以安全地检查 mutex->holder 判断唤醒原因：
     * - unlock 路径将 mutex->holder 设为当前线程
     * - 超时路径不会
     * - destroy 路径已将 kobj_type 设为哨兵，此时应返回 -EIDRM
     */

    /* 检查互斥锁是否在等待期间被销毁（哨兵检测） */
    if (mutex->kobj.kobj_type != MK_MUTEX_KOBJ_TYPE)
    {
        mk_slist_del(&cur->wait_node);
        mk_slist_init(&cur->wait_node);
        mutex_demote_priority(mutex, mutex->holder);
        mk_cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    if (mutex->holder == cur)
    {
        /* 被 unlock 成功唤醒，已获得互斥锁（已从 wait_list 移除） */
        mk_cpulock_set(status);
        result = 0;
        goto out_release;
    }

    /* 超时唤醒：从等待队列中移除自身，降级 holder 优先级 */
    mk_slist_del(&cur->wait_node);
    mk_slist_init(&cur->wait_node);
    mutex_demote_priority(mutex, mutex->holder);

    mk_cpulock_set(status);
    result = -ETIMEDOUT;

out_release:
    mk_kobject_release_dec_and_check(&mutex->kobj);
    return result;
}

/**
 * @brief 锁定互斥锁 (永久等待)
 */
int mk_mutex_lock(mk_mutex_t *mutex)
{
    return mutex_lock_inner(mutex, MK_WAIT_FOREVER_NS);
}

/**
 * @brief 带毫秒超时的锁定互斥锁
 *
 * @param timeout_ms 超时毫秒数。0=不等待，MK_WAIT_FOREVER=永久等待
 */
int mk_mutex_lock_timeout(mk_mutex_t *mutex, umword_t timeout_ms)
{
    if (timeout_ms == MK_WAIT_FOREVER)
        return mutex_lock_inner(mutex, MK_WAIT_FOREVER_NS);
    return mutex_lock_inner(mutex, MK_MS_TO_NS(timeout_ms));
}

/**
 * @brief 带纳秒超时的锁定互斥锁
 *
 * @param timeout_ns 超时纳秒数。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 */
int mk_mutex_lock_timeout_ns(mk_mutex_t *mutex, uint64_t timeout_ns)
{
    return mutex_lock_inner(mutex, timeout_ns);
}

/**
 * @brief 尝试锁定互斥锁 (非阻塞)
 */
int mk_mutex_trylock(mk_mutex_t *mutex)
{
    mk_thread_t *cur = mk_thread_get_current();
    mword_t status;
    int ret;

    status = mk_cpulock_lock();

    if (mutex->holder == NULL)
    {
        mutex->holder = cur;
        mutex->saved_prio = mk_thread_get_prio(cur);
        cur->original_prio = mk_thread_get_prio(cur);
        mutex->lock_count = 1;
        ret = 0;
    }
    else if (mutex->holder == cur && mutex->type == MK_MUTEX_RECURSIVE)
    {
        mutex->lock_count++;
        ret = 0;
    }
    else
    {
        ret = -EBUSY;
    }

    mk_cpulock_set(status);
    return ret;
}

/**
 * @brief 解锁互斥锁
 *
 * 如果等待队列不为空，将互斥锁转交给最高优先级等待者。
 * 恢复当前持有者的原始优先级（优先级继承回退）。
 */
int mk_mutex_unlock(mk_mutex_t *mutex)
{
    mk_thread_t *cur = mk_thread_get_current();
    mk_thread_t *waiter;
    mk_slist_head_t *first;
    mword_t status;
    bool_t need_resched = FALSE;

    status = mk_cpulock_lock();

    /* 权限检查：只有持有者才能解锁 */
    if (mutex->holder != cur)
    {
        mk_cpulock_set(status);
        return -EPERM;
    }

    /* 递归锁：计数 > 1 时仅递减计数，不释放 */
    if (mutex->type == MK_MUTEX_RECURSIVE && mutex->lock_count > 1)
    {
        mutex->lock_count--;
        mk_cpulock_set(status);
        return 0;
    }

    /* 即将释放：清零计数 */
    mutex->lock_count = 0;

    if (mk_slist_is_empty(&mutex->wait_list))
    {
        /* 无等待者，直接释放 */
        mutex->holder = NULL;
        mutex_restore_priority(cur);
        mk_cpulock_set(status);
        return 0;
    }

    /* 有等待者：将互斥锁转交给最高优先级等待者 */
    first = mk_slist_first(&mutex->wait_list);
    waiter = container_of(first, mk_thread_t, wait_node);

    /* 从等待队列中移除 */
    mk_slist_del(&waiter->wait_node);
    mk_slist_init(&waiter->wait_node);

    /* 清除等待者的超时定时器 */
    mk_timer_stop(&waiter->sleep_timer);

    /* 转交互斥锁 */
    mutex->holder = waiter;
    mutex->saved_prio = mk_thread_get_prio(waiter);

    /*
     * 重要：先恢复/降级当前线程的优先级，再将等待者加入就绪队列。
     * 若先 mk_scheduler_add 再恢复优先级，mk_scheduler_add 时 cur
     * 仍处于 PI 提升状态 (sche.prio > 实际所在链表)，可能导致
     * mk_scheduler_next 跨链表轮转计算出无效对象。
     *
     * 降级时扫描剩余等待者：若还有高优先级等待者，holder 优先级保持提升。
     */
    mutex_demote_priority(mutex, cur);

    mk_thread_set_state(waiter, MK_THREAD_READY);
    /* 将等待者加入就绪队列，mk_scheduler_add 返回 1 表示需要重新调度 */
    need_resched = mk_scheduler_add(&waiter->sche);

    /* 双重检查：等待者优先级是否高于当前线程 */
    if (!need_resched && mk_thread_get_prio(waiter) > mk_thread_get_prio(cur))
    {
        need_resched = TRUE;
    }

    mk_cpulock_set(status);

    /* 触发重新调度 */
    if (need_resched)
    {
        mk_thread_schedule();
    }

    return 0;
}

/**
 * @brief 销毁动态创建的互斥锁
 */
void mk_mutex_destroy(mk_mutex_t *mutex)
{
    mk_thread_t *cur = mk_thread_get_current();
    bool_t need_resched = FALSE;
    mword_t status;
    mk_thread_t *th;
    int refs;

    status = mk_cpulock_lock();

    /*
     * 仅在最后一个 handle 被释放（handle_refs == 0，即 mk_task_sync_free
     * 已将当前 handle 的引用移除且无其他 task 持有 handle）时标记对象
     * 为已销毁。临时引用（如线程阻塞期间通过 mk_kobject_ref_inc 持有）
     * 不影响此判断，因为它们不经过 mk_task_sync_alloc/mk_task_sync_free。
     */
    refs = mk_kobject_handle_ref_val(&mutex->kobj);
    if (refs == 0)
    {
        /*
         * 设置 kobj_type 哨兵，确保 mutex_lock_inner 中所有检查点
         * 都能检测到互斥锁已被销毁。与 mk_condvar_destroy / mk_rwlock_destroy
         * 保持一致的销毁语义。
         */
        mutex->kobj.kobj_type = MK_BASE_KOBJ_TYPE;

        /* 强制唤醒所有等待者 */
        while (!mk_slist_is_empty(&mutex->wait_list))
        {
            th = container_of(mk_slist_first(&mutex->wait_list), mk_thread_t, wait_node);
            /*
             * mk_thread_force_wakeup 始终调用 __thread_wakeup_common，
             * 无条件摘除 wait_node 并设置 MK_THREAD_WAKEUP_FORCE 标志。
             *
             * 被唤醒的线程在 mk_schedule_timeout_ns 中检测 FORCE 标志，
             * 返回 -ECANCELED，经由 mutex_lock_inner 的 ret < 0 路径
             * 传播给调用者。
             */
            if (mk_thread_force_wakeup(th))
                need_resched |= TRUE;
        }

        /* 销毁后若持有者是当前线程，恢复其原始优先级 */
        if (mutex->holder == cur)
        {
            mutex_restore_priority(cur);
        }
        mutex->holder = NULL;

        mk_cpulock_set(status);

        /*
         * 让出 CPU 使被唤醒的等待者有机会运行，
         * 确保它们在互斥锁内存被释放前安全退出。
         */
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
     * 当计数归零时自动调用 mutex_release 释放内存。
     * 注意：仅对 mk_mutex_create 创建的动态互斥锁有效，
     * mk_mutex_init 初始化的静态互斥锁不应调用 mk_mutex_destroy。
     */
    mk_kobject_list_remove(&mutex->kobj);
}

/**
 * @brief 释放线程在 task 中持有的所有互斥锁
 *
 * 遍历 task 的 sync_table，对每个被 th 持有的 mutex，
 * 强制唤醒所有等待者并将 holder 置 NULL。
 * 由 thread_release 在 zombie 回收时调用。
 */
bool_t mk_mutex_cleanup_for_thread(mk_task_t *tk, mk_thread_t *th)
{
    bool_t need_resched = FALSE;
    mword_t status = mk_cpulock_lock();

    for (int i = 0; i < MK_TASK_SYNC_MAX; i++)
    {
        mk_kobject_t *kobj_sync = tk->sync_table[i];

        if (!kobj_sync || kobj_sync->kobj_type != MK_MUTEX_KOBJ_TYPE)
            continue;

        mk_mutex_t *mtx = container_of(kobj_sync, mk_mutex_t, kobj);

        if (mtx->holder == th)
        {
            mk_thread_t *waiter, *tmp;
            mk_slist_foreach_safe(waiter, tmp, &mtx->wait_list, wait_node)
            {
                need_resched |= mk_thread_force_wakeup(waiter);
            }
            mtx->holder = NULL;
        }
    }

    mk_cpulock_set(status);
    return need_resched;
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_mutex_create);
MK_EXPORT_SYMBOL(mk_mutex_lock);
MK_EXPORT_SYMBOL(mk_mutex_unlock);
MK_EXPORT_SYMBOL(mk_mutex_destroy);
MK_EXPORT_SYMBOL(mk_mutex_trylock);
MK_EXPORT_SYMBOL(mk_mutex_init);
MK_EXPORT_SYMBOL(mk_mutex_init_typed);
