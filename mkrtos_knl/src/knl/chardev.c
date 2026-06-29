/**
 * @file chardev.c
 * @author ATShining (1358745329@qq.com)
 * @brief 字符设备框架实现
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <chardev.h>
#include <poll.h>
#include <string.h>
#include <err.h>
#include <mutex.h>
#include <auto_call.h>

/**
 * @brief 全局设备链表头（由 chardev_list_lock 保护）
 */
static mk_slist_head_t chardev_list = SLIST_HEAD_INIT(chardev_list);

/**
 * @brief 全局字符设备链表互斥锁
 */
static mk_mutex_t chardev_list_lock;

int mk_chardev_register(mk_chardev_t *dev)
{
    mk_chardev_t *exist;
    int ret = 0;

    if (!dev || !dev->name)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&chardev_list_lock);

    /* 检查是否已注册同名设备 */
    mk_slist_foreach(exist, &chardev_list, node)
    {
        if (exist->name && strcmp(exist->name, dev->name) == 0)
        {
            ret = -EEXIST;
            goto out;
        }
    }

    mk_spinlock_init(&dev->lock);
    mk_ref_counter_init(&dev->ref);
    mk_slist_init(&dev->poll_waiters);
    INIT_SLIST_HEAD(&dev->node);
    mk_slist_add_append(&chardev_list, &dev->node);

out:
    mk_mutex_unlock(&chardev_list_lock);
    return ret;
}

mk_chardev_t *mk_chardev_find(const char *name)
{
    mk_chardev_t *dev;
    mk_chardev_t *found = NULL;

    if (!name)
    {
        return NULL;
    }

    mk_mutex_lock(&chardev_list_lock);

    mk_slist_foreach(dev, &chardev_list, node)
    {
        if (dev->name && strcmp(dev->name, name) == 0)
        {
            found = dev;
            mk_ref_counter_inc(&found->ref);
            break;
        }
    }

    mk_mutex_unlock(&chardev_list_lock);
    return found;
}

void mk_chardev_put(mk_chardev_t *dev)
{
    if (!dev)
    {
        return;
    }

    mk_ref_counter_dec(&dev->ref);
}

int mk_chardev_unregister(mk_chardev_t *dev)
{
    mk_chardev_t *iter;
    bool_t found = FALSE;

    if (!dev)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&chardev_list_lock);

    /* 验证设备确实在全局链表中 */
    mk_slist_foreach(iter, &chardev_list, node)
    {
        if (iter == dev)
        {
            found = TRUE;
            break;
        }
    }

    if (!found)
    {
        mk_mutex_unlock(&chardev_list_lock);
        return -ENOENT;
    }

    /* 从全局链表移除 */
    mk_slist_del(&dev->node);

    mk_mutex_unlock(&chardev_list_lock);

    return 0;
}

int mk_chardev_open(mk_chardev_t *dev, int flags)
{
    if (!dev)
    {
        return -EINVAL;
    }

    dev->flags = flags;

    if (dev->ops && dev->ops->open)
    {
        return dev->ops->open(dev->priv, flags);
    }

    return 0;
}

int mk_chardev_close(mk_chardev_t *dev)
{
    if (!dev)
    {
        return -EINVAL;
    }

    dev->flags = 0;

    if (dev->ops && dev->ops->close)
    {
        return dev->ops->close(dev->priv);
    }

    return 0;
}

int mk_chardev_write(mk_chardev_t *dev, const uint8_t *buf, size_t len, int flags)
{
    if (!dev || !dev->ops || !dev->ops->write)
    {
        return -EINVAL;
    }

    /*
     * 注意：框架层不使用 spinlock 保护 write。
     * 原因：若驱动内部实现阻塞写（如 mk_sem_wait 等待 TX 完成），
     * spinlock 会关闭中断导致永远死锁。并发保护由驱动自行处理。
     */
    return dev->ops->write(dev->priv, buf, len, flags);
}

int mk_chardev_read(mk_chardev_t *dev, uint8_t *buf, size_t len, int flags)
{
    if (!dev || !dev->ops || !dev->ops->read)
    {
        return -EINVAL;
    }

    /*
     * 注意：框架层不使用 spinlock 保护 read。
     * 原因：若驱动内部实现阻塞读（如 mk_sem_wait 等待数据到达），
     * spinlock 会关闭中断导致永远死锁。并发保护由驱动自行处理。
     */
    return dev->ops->read(dev->priv, buf, len, flags);
}

int mk_chardev_ioctl(mk_chardev_t *dev, int cmd, void *arg)
{
    int ret;
    umword_t state;

    if (!dev || !dev->ops || !dev->ops->ioctl)
    {
        return -EINVAL;
    }

    state = mk_spinlock_lock(&dev->lock);
    ret = dev->ops->ioctl(dev->priv, cmd, arg);
    mk_spinlock_set(&dev->lock, state);

    return ret;
}

mk_chardev_t *mk_chardev_first(void)
{
    mk_chardev_t *first = NULL;

    mk_mutex_lock(&chardev_list_lock);

    if (!mk_slist_is_empty(&chardev_list))
    {
        first = slist_entry(mk_slist_first(&chardev_list), mk_chardev_t, node);
        mk_ref_counter_inc(&first->ref);
    }

    mk_mutex_unlock(&chardev_list_lock);
    return first;
}

mk_chardev_t *mk_chardev_next(mk_chardev_t *dev)
{
    mk_chardev_t *next_dev = NULL;

    if (!dev)
    {
        return NULL;
    }

    mk_mutex_lock(&chardev_list_lock);

    if (!mk_slist_is_empty(&chardev_list))
    {
        mk_slist_head_t *next = dev->node.next;
        if (next != &chardev_list)
        {
            next_dev = slist_entry(next, mk_chardev_t, node);
            mk_ref_counter_inc(&next_dev->ref);
        }
    }

    mk_mutex_unlock(&chardev_list_lock);
    return next_dev;
}

int mk_chardev_poll(mk_chardev_t *dev, int events)
{
    if (!dev || !dev->ops)
        return POLLERR;

    if (dev->ops->poll)
        return dev->ops->poll(dev->priv, events);

    /* 驱动未实现 poll 回调：默认设备始终可读可写 */
    return events & (POLLIN | POLLOUT);
}

bool_t mk_chardev_poll_notify(mk_chardev_t *dev)
{
    mk_poll_waiter_t *pw;
    mk_poll_waiter_t *tmp;
    bool_t need_resched = FALSE;
    mword_t s;

    if (!dev)
        return FALSE;

    s = mk_cpulock_lock();

    mk_slist_foreach_safe(pw, tmp, &dev->poll_waiters, node)
    {
        /* 从链表中移除 waiter 并唤醒其线程 */
        mk_slist_del(&pw->node);
        if (mk_thread_signal_wakeup(pw->thread))
            need_resched = TRUE;
    }

    mk_cpulock_set(s);

    return need_resched;
}

/* ================================================================
 * 框架初始化
 * ================================================================ */

/**
 * @brief 字符设备框架初始化
 *
 * 初始化 chardev_list_lock mutex。必须在 MK_INIT_LOW_HARD (102) 阶段完成，
 * 因为后续 MK_INIT_HIGH_HAD (103) 中的驱动注册会调用 mk_chardev_register。
 */
static void chardev_init(void)
{
    mk_mutex_init(&chardev_list_lock);
}

MK_INIT_LOW_HARD(chardev_init);
