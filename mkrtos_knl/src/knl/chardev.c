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
#include <string.h>
#include <err.h>

/**
 * @brief 全局设备链表头
 */
static slist_head_t chardev_list = SLIST_HEAD_INIT(chardev_list);

int chardev_register(chardev_t *dev)
{
    chardev_t *exist;

    if (!dev || !dev->name)
    {
        return -EINVAL;
    }

    /* 检查是否已注册同名设备 */
    slist_foreach(exist, &chardev_list, node)
    {
        if (exist->name && strcmp(exist->name, dev->name) == 0)
        {
            return -EEXIST;
        }
    }

    spinlock_init(&dev->lock);
    INIT_SLIST_HEAD(&dev->node);
    slist_add_append(&chardev_list, &dev->node);

    return 0;
}

chardev_t *chardev_find(const char *name)
{
    chardev_t *dev;

    if (!name)
    {
        return NULL;
    }

    slist_foreach(dev, &chardev_list, node)
    {
        if (dev->name && strcmp(dev->name, name) == 0)
        {
            return dev;
        }
    }

    return NULL;
}

int chardev_open(chardev_t *dev, int flags)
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

int chardev_close(chardev_t *dev)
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

int chardev_write(chardev_t *dev, const uint8_t *buf, size_t len, int flags)
{
    if (!dev || !dev->ops || !dev->ops->write)
    {
        return -EINVAL;
    }

    /*
     * 注意：框架层不使用 spinlock 保护 write。
     * 原因：若驱动内部实现阻塞写（如 sem_wait 等待 TX 完成），
     * spinlock 会关闭中断导致永远死锁。并发保护由驱动自行处理。
     */
    return dev->ops->write(dev->priv, buf, len, flags);
}

int chardev_read(chardev_t *dev, uint8_t *buf, size_t len, int flags)
{
    if (!dev || !dev->ops || !dev->ops->read)
    {
        return -EINVAL;
    }

    /*
     * 注意：框架层不使用 spinlock 保护 read。
     * 原因：若驱动内部实现阻塞读（如 sem_wait 等待数据到达），
     * spinlock 会关闭中断导致永远死锁。并发保护由驱动自行处理。
     */
    return dev->ops->read(dev->priv, buf, len, flags);
}

int chardev_ioctl(chardev_t *dev, int cmd, void *arg)
{
    int ret;
    umword_t state;

    if (!dev || !dev->ops || !dev->ops->ioctl)
    {
        return -EINVAL;
    }

    state = spinlock_lock(&dev->lock);
    ret = dev->ops->ioctl(dev->priv, cmd, arg);
    spinlock_set(&dev->lock, state);

    return ret;
}

chardev_t *chardev_first(void)
{
    if (slist_is_empty(&chardev_list))
    {
        return NULL;
    }
    return slist_entry(slist_first(&chardev_list), chardev_t, node);
}

chardev_t *chardev_next(chardev_t *dev)
{
    if (!dev || slist_is_empty(&chardev_list))
    {
        return NULL;
    }

    slist_head_t *next = dev->node.next;
    if (next == &chardev_list)
    {
        return NULL;
    }

    return slist_entry(next, chardev_t, node);
}
