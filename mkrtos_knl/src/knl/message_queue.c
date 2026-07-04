/**
 * @file message_queue.c
 * @author ATShining (1358745329@qq.com)
 * @brief 消息队列实现 — 环形 FIFO，定长消息，支持超时收发、中断发送
 * @version 0.4
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 消息队列是线程间通信的核心机制（环形 FIFO）：
 * - 初始化时指定固定消息大小（msg_size），池为 head/tail 环形缓冲区。
 * - 零消息头开销：每个槽位仅存储 msg_size 字节数据。
 * - 无分裂/合并，零碎片，池利用率 100%。
 * - 发送方满阻塞/超时，接收方空阻塞/超时。
 * - 中断上下文通过 mk_mq_send_from_isr 发送（环形写入 + 延迟调度）。
 * - 等待队列严格按线程优先级降序排列。
 */
#include <message_queue.h>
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
#include <string.h>

/* ================================================================
 * 内部辅助函数
 * ================================================================ */

/**
 * @brief 获取环形缓冲区中指定索引的槽位地址
 */
static inline uint8_t *mq_slot_addr(mk_message_queue_t *mq, size_t idx)
{
    return mq->pool + idx * mq->msg_size;
}

/**
 * @brief 检测队列是否已满
 *
 * @return TRUE 队列满，FALSE 有空间
 */
static bool_t mq_is_full(mk_message_queue_t *mq)
{
    if (mq->max_msgs > 0 && mq->msg_count >= mq->max_msgs)
    {
        return TRUE;
    }
    if (mq->msg_count >= mq->capacity)
    {
        return TRUE;
    }
    return FALSE;
}

/* ================================================================
 * 公共 API — 初始化/销毁
 * ================================================================ */

/**
 * @brief 静态初始化消息队列（外部传入环形缓冲区）
 *
 * @return TRUE 成功，FALSE 参数无效
 */
bool_t mk_mq_init(mk_message_queue_t *mq, void *pool, size_t pool_size,
               size_t max_msgs, size_t msg_size)
{
    size_t num_slots;

    /* msg_size 必须为正，且至少能容纳一个槽位 */
    if (msg_size == 0)
    {
        return FALSE;
    }
    num_slots = pool_size / msg_size;
    if (num_slots < 1)
    {
        return FALSE;
    }

    mk_kobject_init(&mq->kobj, MK_MESSAGE_QUEUE_KOBJ_TYPE);
    mq->max_msgs = max_msgs;
    mq->msg_count = 0;
    mq->msg_size = msg_size;
    mq->pool_size = pool_size;
    mq->capacity = num_slots;
    mq->head = 0;
    mq->tail = 0;
    mq->pool = (uint8_t *)pool;
    mq->pool_is_external = TRUE;
    mk_slist_init(&mq->recv_wait);
    mk_slist_init(&mq->send_wait);
    mk_kobject_set_name(&mq->kobj, "mq  ");

    return TRUE;
}

/**
 * @brief 清理静态初始化的消息队列
 */
void mk_mq_deinit(mk_message_queue_t *mq)
{
    bool_t need_resched = FALSE;
    mword_t status;
    int refs;

    status = mk_cpulock_lock();

    /*
     * 仅在最后一个 handle 被释放（handle_refs == 0）时标记对象
     * 为已销毁。若存在其他 handle，跳过哨兵设置和等待者唤醒。
     */
    refs = mk_kobject_handle_ref_val(&mq->kobj);
    if (refs == 0)
    {
        /* 强制唤醒所有接收者 */
        while (!mk_slist_is_empty(&mq->recv_wait))
        {
            mk_thread_t *th = container_of(mk_slist_first(&mq->recv_wait), mk_thread_t, wait_node);
            if (mk_thread_force_wakeup(th))
                need_resched |= TRUE;
        }

        /* 强制唤醒所有发送者 */
        while (!mk_slist_is_empty(&mq->send_wait))
        {
            mk_thread_t *th = container_of(mk_slist_first(&mq->send_wait), mk_thread_t, wait_node);
            if (mk_thread_force_wakeup(th))
                need_resched |= TRUE;
        }

        /* 重置环形缓冲区 */
        mq->head = 0;
        mq->tail = 0;

        /* 销毁哨兵 */
        mq->msg_count = (size_t)-1;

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
}

/**
 * @brief 动态创建消息队列
 */
static bool_t mq_release(mk_kobject_t *kobj)
{
    mk_message_queue_t *mq = container_of(kobj, mk_message_queue_t, kobj);

    if (!mq->pool_is_external)
    {
        mk_kmem_free(mq->pool);
    }
    mk_kmem_free(mq);
    return FALSE;
}

mk_message_queue_t *mk_mq_create(size_t max_msgs, size_t msg_size)
{
    mk_message_queue_t *mq;
    size_t pool_size;
    void *pool;

    if (msg_size == 0 || max_msgs == 0)
    {
        return NULL;
    }

    pool_size = max_msgs * msg_size;

    mq = mk_kmem_alloc_named(sizeof(mk_message_queue_t), "mq ");
    if (!mq)
    {
        return NULL;
    }

    pool = mk_kmem_alloc(pool_size);
    if (!pool)
    {
        mk_kmem_free(mq);
        return NULL;
    }

    mk_mq_init(mq, pool, pool_size, max_msgs, msg_size);
    /* mk_mq_init 参数已经过 mk_mq_create 入口校验，必定成功 */
    mq->pool_is_external = FALSE;
    mq->kobj.release = mq_release;
    mk_kobject_list_add(&mq->kobj);
    return mq;
}

/**
 * @brief 创建/打开命名消息队列（跨进程共享）
 */
mk_message_queue_t *mk_mq_create_named(const char *name, size_t max_msgs,
                                  size_t msg_size, bool_t *existed)
{
    mk_kobject_t *existing;
    mk_message_queue_t *mq;

    if (!name)
        return NULL;

    /* 若同名 mq 已存在，直接返回 */
    existing = mk_sync_name_lookup(name, MK_MESSAGE_QUEUE_KOBJ_TYPE);
    if (existing)
    {
        if (existed)
            *existed = TRUE;
        return container_of(existing, mk_message_queue_t, kobj);
    }

    /* 创建新 mq */
    mq = mk_mq_create(max_msgs, msg_size);
    if (!mq)
        return NULL;

    /* 注册名称 → kobject 映射 */
    if (mk_sync_name_register(name, &mq->kobj, MK_MESSAGE_QUEUE_KOBJ_TYPE) < 0)
    {
        /* 注册失败：销毁对象 */
        mk_kobject_list_remove(&mq->kobj);
        return NULL;
    }

    if (existed)
        *existed = FALSE;
    return mq;
}

/**
 * @brief 销毁动态创建的消息队列
 */
void mk_mq_destroy(mk_message_queue_t *mq)
{
    /*
     * 保护：若对 mk_mq_init() 初始化的静态队列误调用 mk_mq_destroy()，
     * 仅执行清理逻辑，不尝试释放外部管理的内存。
     */
    if (mq->pool_is_external)
    {
        mk_mq_deinit(mq);
        return;
    }

    mk_mq_deinit(mq);
    mk_kobject_list_remove(&mq->kobj);
}

/* ================================================================
 * 发送逻辑
 * ================================================================ */

/**
 * @brief 发送消息的内部实现（环形 FIFO 写入）
 *
 * @return 0 成功，-ETIMEDOUT 超时，-EIDRM 已销毁
 */
static int mq_send_inner(mk_message_queue_t *mq, const void *data,
                         uint64_t timeout_ns)
{
    mk_thread_t *cur = mk_thread_get_current();
    mword_t status;
    bool_t need_resched = FALSE;
    uint8_t *dst;
    int result;

    status = mk_cpulock_lock();

    if (mq->msg_count == (size_t)-1)
    {
        mk_cpulock_set(status);
        return -EIDRM;
    }

    /*
     * 增加引用计数防止操作期间消息队列被 mk_mq_destroy 释放内存。
     * 快慢路径均持有引用，在 out_release 统一释放。
     * 与 condvar/rwlock/mutex/semaphore 保持一致。
     */
    mk_kobject_ref_inc(&mq->kobj);

    /* 快速路径：队列未满 */
    if (!mq_is_full(mq))
    {
        goto do_send;
    }

    /* 非阻塞：队列满，立即返回 */
    if (timeout_ns == 0)
    {
        mk_cpulock_set(status);
        result = -ETIMEDOUT;
        goto out_release;
    }

    /* 慢速路径：队列满，阻塞等待 */
    mk_wait_add_waiter_prio(&mq->send_wait, cur);

    {
        int64_t __ret = mk_schedule_timeout_ns(timeout_ns);

        /*
         * 异常唤醒：检测哨兵以区分销毁唤醒。
         * 与 mutex/condvar/rwlock/semaphore 保持一致。
         */
        if (__ret < 0)
        {
            mk_cpulock_set(status);
            if (mq->msg_count == (size_t)-1)
                result = -EIDRM;
            else
                result = (int)__ret;
            goto out_release;
        }
    }

    /* 销毁哨兵检测（ret >= 0 路径） */
    if (mq->msg_count == (size_t)-1)
    {
        mk_cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    if (!mq_is_full(mq))
    {
        goto do_send;
    }

    mk_cpulock_set(status);
    result = -ETIMEDOUT;
    goto out_release;

do_send:
    /* 环形写入：将 msg_size 字节拷贝到 tail 位置 */
    dst = mq_slot_addr(mq, mq->tail);
    if (data)
    {
        memcpy(dst, data, mq->msg_size);
    }
    else
    {
        memset(dst, 0, mq->msg_size);
    }
    mq->tail = (mq->tail + 1) % mq->capacity;
    mq->msg_count++;

    mk_wait_wake_highest_prio(&mq->recv_wait, &need_resched);

    mk_cpulock_set(status);

    if (need_resched)
    {
        mk_thread_schedule();
    }

    result = 0;

out_release:
    mk_kobject_release_dec_and_check(&mq->kobj);
    return result;
}

int mk_mq_send(mk_message_queue_t *mq, const void *data)
{
    return mq_send_inner(mq, data, MK_WAIT_FOREVER_NS);
}

int mk_mq_send_timeout(mk_message_queue_t *mq, const void *data,
                    umword_t timeout_ms)
{
    if (timeout_ms == MK_WAIT_FOREVER)
        return mq_send_inner(mq, data, MK_WAIT_FOREVER_NS);
    return mq_send_inner(mq, data, MK_MS_TO_NS(timeout_ms));
}

int mk_mq_send_timeout_ns(mk_message_queue_t *mq, const void *data,
                       uint64_t timeout_ns)
{
    return mq_send_inner(mq, data, timeout_ns);
}

/**
 * @brief 非阻塞发送的公共实现（环形 FIFO 写入）
 */
static int mq_send_nonblock(mk_message_queue_t *mq, const void *data,
                            bool_t from_isr)
{
    mword_t status;
    bool_t need_resched = FALSE;
    uint8_t *dst;

    status = mk_cpulock_lock();

    if (mq->msg_count == (size_t)-1)
    {
        mk_cpulock_set(status);
        return -EIDRM;
    }

    if (mq_is_full(mq))
    {
        mk_cpulock_set(status);
        return -EAGAIN;
    }

    /* 环形写入：将 msg_size 字节拷贝到 tail 位置 */
    dst = mq_slot_addr(mq, mq->tail);
    if (data)
    {
        memcpy(dst, data, mq->msg_size);
    }
    else
    {
        memset(dst, 0, mq->msg_size);
    }
    mq->tail = (mq->tail + 1) % mq->capacity;
    mq->msg_count++;

    mk_wait_wake_highest_prio(&mq->recv_wait, &need_resched);

    mk_cpulock_set(status);

    if (need_resched)
    {
        if (from_isr)
        {
            mk_thread_schedule_defer();
        }
        else
        {
            mk_thread_schedule();
        }
    }

    return 0;
}

int mk_mq_try_send(mk_message_queue_t *mq, const void *data)
{
    return mq_send_nonblock(mq, data, FALSE);
}

int mk_mq_send_from_isr(mk_message_queue_t *mq, const void *data)
{
    return mq_send_nonblock(mq, data, TRUE);
}

/* ================================================================
 * 接收逻辑
 * ================================================================ */

/**
 * @brief 接收消息的内部实现（环形 FIFO 读取）
 *
 * @return msg_size 成功，-ETIMEDOUT 超时，-EIDRM 已销毁
 */
static ssize_t mq_recv_inner(mk_message_queue_t *mq, void *buf,
                             uint64_t timeout_ns)
{
    mk_thread_t *cur = mk_thread_get_current();
    mword_t status;
    bool_t need_resched = FALSE;
    ssize_t msg_size;
    ssize_t result;

    status = mk_cpulock_lock();

    if (mq->msg_count == (size_t)-1)
    {
        mk_cpulock_set(status);
        return -EIDRM;
    }

    /*
     * 增加引用计数防止操作期间消息队列被 mk_mq_destroy 释放内存。
     * 快慢路径均持有引用，在 out_release 统一释放。
     */
    mk_kobject_ref_inc(&mq->kobj);

    if (mq->msg_count > 0)
    {
        goto do_recv;
    }

    /* 非阻塞：队列空，立即返回 */
    if (timeout_ns == 0)
    {
        mk_cpulock_set(status);
        result = -ETIMEDOUT;
        goto out_release;
    }

    /* 慢速路径：队列空，阻塞等待 */
    mk_wait_add_waiter_prio(&mq->recv_wait, cur);

    {
        int64_t __ret = mk_schedule_timeout_ns(timeout_ns);

        /*
         * 异常唤醒：检测哨兵以区分销毁唤醒。
         */
        if (__ret < 0)
        {
            mk_cpulock_set(status);
            if (mq->msg_count == (size_t)-1)
                result = -EIDRM;
            else
                result = (ssize_t)__ret;
            goto out_release;
        }
    }

    if (mq->msg_count > 0 && mq->msg_count != (size_t)-1)
    {
        goto do_recv;
    }

    if (mq->msg_count == (size_t)-1)
    {
        mk_cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    mk_cpulock_set(status);
    result = -ETIMEDOUT;
    goto out_release;

do_recv:
    msg_size = (ssize_t)mq->msg_size;

    /*
     * 在移动 head 前拷贝数据。
     * 必须保持此顺序：ISR 发送者可能同时从 tail 写入，
     * 但 head 只被接收方修改，且均在 cpulock 保护下，无竞争。
     */
    if (buf)
    {
        memcpy(buf, mq_slot_addr(mq, mq->head), mq->msg_size);
    }

    mq->head = (mq->head + 1) % mq->capacity;
    mq->msg_count--;

    mk_wait_wake_highest_prio(&mq->send_wait, &need_resched);

    mk_cpulock_set(status);

    if (need_resched)
    {
        mk_thread_schedule();
    }

    result = msg_size;

out_release:
    mk_kobject_release_dec_and_check(&mq->kobj);
    return result;
}

ssize_t mk_mq_recv(mk_message_queue_t *mq, void *buf)
{
    return mq_recv_inner(mq, buf, MK_WAIT_FOREVER_NS);
}

ssize_t mk_mq_recv_timeout(mk_message_queue_t *mq, void *buf,
                        umword_t timeout_ms)
{
    if (timeout_ms == MK_WAIT_FOREVER)
        return mq_recv_inner(mq, buf, MK_WAIT_FOREVER_NS);
    return mq_recv_inner(mq, buf, MK_MS_TO_NS(timeout_ms));
}

ssize_t mk_mq_recv_timeout_ns(mk_message_queue_t *mq, void *buf,
                           uint64_t timeout_ns)
{
    return mq_recv_inner(mq, buf, timeout_ns);
}

/* ================================================================
 * 查询接口
 * ================================================================ */

size_t mk_mq_get_count(mk_message_queue_t *mq)
{
    mword_t status;
    size_t count;

    status = mk_cpulock_lock();
    count = mq->msg_count;
    mk_cpulock_set(status);

    /* 哨兵值保护：销毁后返回 0 而非 (size_t)-1 */
    return (count == (size_t)-1) ? 0 : count;
}

size_t mk_mq_get_free_slots(mk_message_queue_t *mq)
{
    mword_t status;
    size_t limit;
    size_t free_slots;

    status = mk_cpulock_lock();

    if (mq->msg_count == (size_t)-1)
    {
        mk_cpulock_set(status);
        return 0;
    }

    limit = (mq->max_msgs > 0 && mq->max_msgs < mq->capacity)
            ? mq->max_msgs : mq->capacity;
    free_slots = limit - mq->msg_count;
    mk_cpulock_set(status);

    return free_slots;
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_mq_create);
MK_EXPORT_SYMBOL(mk_mq_send);
MK_EXPORT_SYMBOL(mk_mq_recv);
MK_EXPORT_SYMBOL(mk_mq_destroy);
MK_EXPORT_SYMBOL(mk_mq_init);
MK_EXPORT_SYMBOL(mk_mq_deinit);
