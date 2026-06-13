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

int chardev_write(chardev_t *dev, const uint8_t *buf, size_t len)
{
    int ret;
    umword_t state;

    if (!dev || !dev->ops || !dev->ops->write)
    {
        return -EINVAL;
    }

    state = spinlock_lock(&dev->lock);
    ret = dev->ops->write(dev->priv, buf, len);
    spinlock_set(&dev->lock, state);

    return ret;
}

int chardev_read(chardev_t *dev, uint8_t *buf, size_t len)
{
    int ret;
    umword_t state;

    if (!dev || !dev->ops || !dev->ops->read)
    {
        return -EINVAL;
    }

    state = spinlock_lock(&dev->lock);
    ret = dev->ops->read(dev->priv, buf, len);
    spinlock_set(&dev->lock, state);

    return ret;
}
