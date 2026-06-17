/**
 * @file message_queue.c
 * @author ATShining (1358745329@qq.com)
 * @brief 消息队列实现 — 固定槽位内存池，支持超时收发、中断发送
 * @version 0.3
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 消息队列是线程间通信的核心机制：
 * - 初始化时指定固定消息大小，池被划分为等大槽位。
 * - 空闲槽位通过单向链表管理，分配=出链，释放=入链。
 * - 无分裂/合并，零碎片，池利用率 100%（无元数据开销）。
 * - 发送方满阻塞/超时，接收方空阻塞/超时。
 * - 中断上下文通过 mq_send_from_isr 发送（全池内操作 + 延迟调度）。
 * - 等待队列严格按线程优先级降序排列。
 */
#include <message_queue.h>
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
 * 槽位内数据结构
 * ================================================================ */

/**
 * @brief 消息节点（已占用槽位）
 *
 * 占用一个完整槽位，node 链入 msg_list。
 */
typedef struct mq_msg
{
    slist_head_t node;     //!< 消息链表节点
    size_t size;           //!< 实际数据大小
    uint8_t data[];        //!< 柔性数组数据（最大 msg_size 字节）
} mq_msg_t;

/*
 * 空闲槽位复用 slist_head_t 链入 free_list。
 * sizeof(slist_head_t) = 8，小于 mq_msg_t (12+data)，
 * 因此空闲槽位的前 8 字节可直接用作链表节点。
 */

/* ================================================================
 * 内存池分配器（固定槽位，O(1) 分配/释放）
 * ================================================================ */

/**
 * @brief 从池中分配一个空闲槽位
 *
 * @return 成功返回消息指针，无空闲槽位返回 NULL
 * @note 必须在 cpulock 保护下调用
 */
static mq_msg_t *pool_alloc(message_queue_t *mq)
{
    slist_head_t *first;
    mq_msg_t *msg;

    if (slist_is_empty(&mq->free_list))
    {
        return NULL;
    }

    first = slist_first(&mq->free_list);
    slist_del(first);

    msg = (mq_msg_t *)first;
    slist_init(&msg->node);
    mq->free_slots--;

    return msg;
}

/**
 * @brief 将槽位归还池中
 */
static void pool_free(message_queue_t *mq, mq_msg_t *msg)
{
    slist_head_t *node = (slist_head_t *)msg;

    slist_add(&mq->free_list, node);
    mq->free_slots++;
}

/* ================================================================
 * 内部辅助函数
 * ================================================================ */

/**
 * @brief 检测队列是否已满
 *
 * @return TRUE 队列满，FALSE 有空间
 */
static bool_t mq_is_full(message_queue_t *mq)
{
    if (mq->max_msgs > 0 && mq->msg_count >= mq->max_msgs)
    {
        return TRUE;
    }
    if (slist_is_empty(&mq->free_list))
    {
        return TRUE;
    }
    return FALSE;
}

/* ================================================================
 * 公共 API — 初始化/销毁
 * ================================================================ */

/**
 * @brief 静态初始化消息队列（外部传入内存池）
 */
void mq_init(message_queue_t *mq, void *pool, size_t pool_size,
             size_t max_msgs, size_t msg_size)
{
    size_t slot_size = MQ_SLOT_SIZE(msg_size);
    size_t num_slots;
    uint8_t *slot;
    size_t i;

    num_slots = pool_size / slot_size;

    kobject_init(&mq->kobj, MESSAGE_QUEUE_KOBJ_TYPE);
    mq->max_msgs = max_msgs;
    mq->msg_count = 0;
    mq->msg_size = msg_size;
    mq->slot_size = slot_size;
    mq->pool_size = pool_size;
    mq->free_slots = num_slots;
    mq->pool = (uint8_t *)pool;
    mq->pool_is_external = TRUE;
    slist_init(&mq->msg_list);
    slist_init(&mq->free_list);
    slist_init(&mq->recv_wait);
    slist_init(&mq->send_wait);
    kobject_set_name(&mq->kobj, "mq  ");

    /* 将所有槽位加入空闲链表 */
    for (i = 0; i < num_slots; i++)
    {
        slot = mq->pool + i * slot_size;
        slist_add(&mq->free_list, (slist_head_t *)slot);
    }
}

/**
 * @brief 清理静态初始化的消息队列
 */
void mq_deinit(message_queue_t *mq)
{
    bool_t need_resched = FALSE;
    mword_t status;

    status = cpulock_lock();

    /* 唤醒所有接收者 */
    while (!slist_is_empty(&mq->recv_wait))
    {
        bool_t nr = FALSE;

        wait_wake_highest_prio(&mq->recv_wait, &nr);
        need_resched |= nr;
    }

    /* 唤醒所有发送者 */
    while (!slist_is_empty(&mq->send_wait))
    {
        bool_t nr = FALSE;

        wait_wake_highest_prio(&mq->send_wait, &nr);
        need_resched |= nr;
    }

    /* 归还消息链表中的所有槽位到空闲链表 */
    while (!slist_is_empty(&mq->msg_list))
    {
        slist_head_t *first_msg = slist_first(&mq->msg_list);
        mq_msg_t *msg = container_of(first_msg, mq_msg_t, node);

        slist_del(&msg->node);
        pool_free(mq, msg);
    }

    mq->msg_count = 0;

    /* 销毁哨兵 */
    mq->msg_count = (size_t)-1;

    cpulock_set(status);

    if (need_resched)
    {
        thread_schedule();
    }
}

/**
 * @brief 动态创建消息队列
 */
static void mq_release(kobject_t *kobj)
{
    message_queue_t *mq = container_of(kobj, message_queue_t, kobj);

    if (!mq->pool_is_external)
    {
        kmem_free(mq->pool);
    }
    kmem_free(mq);
}

message_queue_t *mq_create(size_t max_msgs, size_t msg_size)
{
    message_queue_t *mq;
    size_t slot_size = MQ_SLOT_SIZE(msg_size);
    size_t pool_size;
    void *pool;

    pool_size = max_msgs * slot_size;

    mq = kmem_alloc(sizeof(message_queue_t));
    if (!mq)
    {
        return NULL;
    }

    pool = kmem_alloc(pool_size);
    if (!pool)
    {
        kmem_free(mq);
        return NULL;
    }

    mq_init(mq, pool, pool_size, max_msgs, msg_size);
    mq->pool_is_external = FALSE;
    mq->kobj.release = mq_release;
    kobject_list_add(&mq->kobj);
    return mq;
}

/**
 * @brief 销毁动态创建的消息队列
 */
void mq_destroy(message_queue_t *mq)
{
    /*
     * 保护：若对 mq_init() 初始化的静态队列误调用 mq_destroy()，
     * 仅执行清理逻辑，不尝试释放外部管理的内存。
     */
    if (mq->pool_is_external)
    {
        mq_deinit(mq);
        return;
    }

    mq_deinit(mq);
    kobject_list_remove(&mq->kobj);
}

/* ================================================================
 * 发送逻辑
 * ================================================================ */

/**
 * @brief 发送消息的内部实现
 *
 * @return 0 成功，-ETIMEDOUT 超时，-EMSGSIZE 超限，-EIDRM 已销毁
 */
static int mq_send_inner(message_queue_t *mq, const void *data, size_t size,
                         uint64_t timeout_ns)
{
    thread_t *cur = thread_get_current();
    mword_t status;
    mq_msg_t *msg;
    bool_t need_resched = FALSE;
    uint8_t *dst;
    const uint8_t *src;
    size_t i;

    /* 入口校验：数据大小不能超过配置的消息大小 */
    if (size > mq->msg_size)
    {
        return -EMSGSIZE;
    }

    status = cpulock_lock();

    if (mq->msg_count == (size_t)-1)
    {
        cpulock_set(status);
        return -EIDRM;
    }

    /* 快速路径：有空闲槽位 */
    if (!mq_is_full(mq))
    {
        goto do_send;
    }

    /* 慢速路径：无空闲槽位，阻塞等待 */
    wait_add_waiter_prio(&mq->send_wait, cur);

    {
        int64_t __ret = schedule_timeout_ns(timeout_ns);

        if (__ret < 0)
        {
            slist_del(&cur->wait_node);
            slist_init(&cur->wait_node);
            cpulock_set(status);
            return (int)__ret;
        }
    }

    if (mq->msg_count == (size_t)-1)
    {
        cpulock_set(status);
        return -EIDRM;
    }

    if (!mq_is_full(mq))
    {
        slist_del(&cur->wait_node);
        slist_init(&cur->wait_node);
        goto do_send;
    }

    slist_del(&cur->wait_node);
    slist_init(&cur->wait_node);
    cpulock_set(status);
    return -ETIMEDOUT;

do_send:
    msg = pool_alloc(mq);
    /* pool_alloc 仅在 free_list 非空时调用，必然成功 */

    if (size > 0 && data)
    {
        dst = msg->data;
        src = (const uint8_t *)data;
        for (i = 0; i < size; i++)
        {
            dst[i] = src[i];
        }
    }
    msg->size = size;

    slist_add_append(&mq->msg_list, &msg->node);
    mq->msg_count++;

    wait_wake_highest_prio(&mq->recv_wait, &need_resched);

    cpulock_set(status);

    if (need_resched)
    {
        thread_schedule();
    }

    return 0;
}

int mq_send(message_queue_t *mq, const void *data, size_t size)
{
    return mq_send_inner(mq, data, size, 0);
}

int mq_send_timeout(message_queue_t *mq, const void *data, size_t size,
                    umword_t timeout_ms)
{
    return mq_send_inner(mq, data, size, MS_TO_NS(timeout_ms));
}

int mq_send_timeout_ns(message_queue_t *mq, const void *data, size_t size,
                       uint64_t timeout_ns)
{
    return mq_send_inner(mq, data, size, timeout_ns);
}

/**
 * @brief 非阻塞发送的公共实现
 */
static int mq_send_nonblock(message_queue_t *mq, const void *data,
                            size_t size, bool_t from_isr)
{
    mword_t status;
    mq_msg_t *msg;
    bool_t need_resched = FALSE;
    uint8_t *dst;
    const uint8_t *src;
    size_t i;

    if (size > mq->msg_size)
    {
        return -EMSGSIZE;
    }

    status = cpulock_lock();

    if (mq->msg_count == (size_t)-1)
    {
        cpulock_set(status);
        return -EIDRM;
    }

    if (mq_is_full(mq))
    {
        cpulock_set(status);
        return -EAGAIN;
    }

    msg = pool_alloc(mq);

    if (size > 0 && data)
    {
        dst = msg->data;
        src = (const uint8_t *)data;
        for (i = 0; i < size; i++)
        {
            dst[i] = src[i];
        }
    }
    msg->size = size;

    slist_add_append(&mq->msg_list, &msg->node);
    mq->msg_count++;

    wait_wake_highest_prio(&mq->recv_wait, &need_resched);

    cpulock_set(status);

    if (need_resched)
    {
        if (from_isr)
        {
            thread_schedule_defer();
        }
        else
        {
            thread_schedule();
        }
    }

    return 0;
}

int mq_try_send(message_queue_t *mq, const void *data, size_t size)
{
    return mq_send_nonblock(mq, data, size, FALSE);
}

int mq_send_from_isr(message_queue_t *mq, const void *data, size_t size)
{
    return mq_send_nonblock(mq, data, size, TRUE);
}

/* ================================================================
 * 接收逻辑
 * ================================================================ */

/**
 * @brief 接收消息的内部实现
 */
static ssize_t mq_recv_inner(message_queue_t *mq, void *buf, size_t buf_size,
                             uint64_t timeout_ns)
{
    thread_t *cur = thread_get_current();
    mword_t status;
    mq_msg_t *msg;
    size_t copy_size;
    size_t orig_size;
    bool_t need_resched = FALSE;
    uint8_t *dst;
    const uint8_t *src;
    size_t i;

    status = cpulock_lock();

    if (!slist_is_empty(&mq->msg_list))
    {
        goto do_recv;
    }

    if (mq->msg_count == (size_t)-1)
    {
        cpulock_set(status);
        return -EIDRM;
    }

    wait_add_waiter_prio(&mq->recv_wait, cur);

    {
        int64_t __ret = schedule_timeout_ns(timeout_ns);

        if (__ret < 0)
        {
            slist_del(&cur->wait_node);
            slist_init(&cur->wait_node);
            cpulock_set(status);
            return (int)__ret;
        }
    }

    if (!slist_is_empty(&mq->msg_list))
    {
        slist_del(&cur->wait_node);
        slist_init(&cur->wait_node);
        goto do_recv;
    }

    if (mq->msg_count == (size_t)-1)
    {
        cpulock_set(status);
        return -EIDRM;
    }

    slist_del(&cur->wait_node);
    slist_init(&cur->wait_node);
    cpulock_set(status);
    return -ETIMEDOUT;

do_recv:
    {
        slist_head_t *first = slist_first(&mq->msg_list);

        msg = container_of(first, mq_msg_t, node);
        slist_del(&msg->node);
    }

    mq->msg_count--;
    orig_size = msg->size;

    /*
     * 在归还槽位前拷贝数据。
     * 必须保持此顺序：若先 pool_free 再解锁，
     * ISR 发送者可能立即复用槽位并覆写数据。
     */
    copy_size = (orig_size < buf_size) ? orig_size : buf_size;
    if (copy_size > 0 && buf)
    {
        dst = (uint8_t *)buf;
        src = msg->data;
        for (i = 0; i < copy_size; i++)
        {
            dst[i] = src[i];
        }
    }

    pool_free(mq, msg);

    wait_wake_highest_prio(&mq->send_wait, &need_resched);

    cpulock_set(status);

    if (need_resched)
    {
        thread_schedule();
    }

    return (ssize_t)orig_size;
}

ssize_t mq_recv(message_queue_t *mq, void *buf, size_t buf_size)
{
    return mq_recv_inner(mq, buf, buf_size, 0);
}

ssize_t mq_recv_timeout(message_queue_t *mq, void *buf, size_t buf_size,
                        umword_t timeout_ms)
{
    return mq_recv_inner(mq, buf, buf_size, MS_TO_NS(timeout_ms));
}

ssize_t mq_recv_timeout_ns(message_queue_t *mq, void *buf, size_t buf_size,
                           uint64_t timeout_ns)
{
    return mq_recv_inner(mq, buf, buf_size, timeout_ns);
}

/* ================================================================
 * 查询接口
 * ================================================================ */

size_t mq_get_count(message_queue_t *mq)
{
    mword_t status;
    size_t count;

    status = cpulock_lock();
    count = mq->msg_count;
    cpulock_set(status);

    /* 哨兵值保护：销毁后返回 0 而非 (size_t)-1 */
    return (count == (size_t)-1) ? 0 : count;
}

size_t mq_get_free_slots(message_queue_t *mq)
{
    mword_t status;
    size_t free_slots;

    status = cpulock_lock();
    free_slots = mq->free_slots;
    cpulock_set(status);

    /* 哨兵值保护：销毁后返回 0 */
    return (mq->msg_count == (size_t)-1) ? 0 : free_slots;
}
