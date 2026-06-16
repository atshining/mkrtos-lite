/**
 * @file blkdev.c
 * @author ATShining (1358745329@qq.com)
 * @brief 块设备驱动框架实现
 * @version 0.2
 * @date 2026-06-16
 *
 * @copyright Copyright (c) 2026
 *
 * 线程安全：
 * - 全局链表由 blkdev_list_lock 保护
 * - blkdev_find / blkdev_foreach / blkdev_register 内部持锁
 * - 各设备 I/O 操作由设备自己的 dev->lock 保护（避免持列表锁期间做 I/O）
 */
#include <blkdev.h>
#include <string.h>
#include <err.h>
#include <spinlock.h>

/* ================================================================
 * 全局块设备链表 + 锁
 * ================================================================ */

static slist_head_t blkdev_list = SLIST_HEAD_INIT(blkdev_list);
static spinlock_t   blkdev_list_lock;

/* ================================================================
 * 注册（持列表锁）
 * ================================================================ */

int blkdev_register(blkdev_t *dev)
{
    blkdev_t *exist;
    umword_t state;

    if (!dev || !dev->name)
    {
        return -EINVAL;
    }

    state = spinlock_lock(&blkdev_list_lock);

    /* 检查同名 */
    slist_foreach(exist, &blkdev_list, node)
    {
        if (exist->name && strcmp(exist->name, dev->name) == 0)
        {
            spinlock_set(&blkdev_list_lock, state);
            return -EEXIST;
        }
    }

    spinlock_init(&dev->lock);
    INIT_SLIST_HEAD(&dev->node);
    slist_add_append(&blkdev_list, &dev->node);

    spinlock_set(&blkdev_list_lock, state);
    return 0;
}

/* ================================================================
 * 查找（持列表锁）
 * ================================================================ */

blkdev_t *blkdev_find(const char *name)
{
    blkdev_t *dev;
    umword_t state;

    if (!name)
    {
        return NULL;
    }

    state = spinlock_lock(&blkdev_list_lock);

    slist_foreach(dev, &blkdev_list, node)
    {
        if (dev->name && strcmp(dev->name, name) == 0)
        {
            spinlock_set(&blkdev_list_lock, state);
            return dev;
        }
    }

    spinlock_set(&blkdev_list_lock, state);
    return NULL;
}

/* ================================================================
 * 遍历（持列表锁，回调在锁内执行）
 * ================================================================ */

int blkdev_foreach(blkdev_foreach_cb_t cb, void *arg)
{
    blkdev_t *dev;
    umword_t state;
    int ret = 0;

    if (!cb) return -EINVAL;

    state = spinlock_lock(&blkdev_list_lock);

    slist_foreach(dev, &blkdev_list, node)
    {
        ret = cb(dev, arg);
        if (ret != 0) break;
    }

    spinlock_set(&blkdev_list_lock, state);
    return ret;
}

/* ================================================================
 * 基本操作（带设备锁）
 * ================================================================ */

int blkdev_read(blkdev_t *dev, uint32_t block, uint32_t off,
                void *buf, uint32_t size)
{
    int ret;
    umword_t state;

    if (!dev || !dev->ops || !dev->ops->read || !buf)
        return -EINVAL;

    state = spinlock_lock(&dev->lock);
    ret = dev->ops->read(dev->priv, block, off, buf, size);
    spinlock_set(&dev->lock, state);
    return ret;
}

int blkdev_write(blkdev_t *dev, uint32_t block, uint32_t off,
                 const void *buf, uint32_t size)
{
    int ret;
    umword_t state;

    if (!dev || !dev->ops || !dev->ops->write || !buf)
        return -EINVAL;

    state = spinlock_lock(&dev->lock);
    ret = dev->ops->write(dev->priv, block, off, buf, size);
    spinlock_set(&dev->lock, state);
    return ret;
}

int blkdev_erase(blkdev_t *dev, uint32_t block)
{
    int ret;
    umword_t state;

    if (!dev || !dev->ops || !dev->ops->erase)
        return -EINVAL;

    state = spinlock_lock(&dev->lock);
    ret = dev->ops->erase(dev->priv, block);
    spinlock_set(&dev->lock, state);
    return ret;
}

int blkdev_sync(blkdev_t *dev)
{
    int ret;
    umword_t state;

    if (!dev || !dev->ops || !dev->ops->sync)
        return -EINVAL;

    state = spinlock_lock(&dev->lock);
    ret = dev->ops->sync(dev->priv);
    spinlock_set(&dev->lock, state);
    return ret;
}

int blkdev_ioctl(blkdev_t *dev, int cmd, void *arg)
{
    int ret;
    umword_t state;

    if (!dev || !dev->ops || !dev->ops->ioctl)
        return -EINVAL;

    state = spinlock_lock(&dev->lock);
    ret = dev->ops->ioctl(dev->priv, cmd, arg);
    spinlock_set(&dev->lock, state);
    return ret;
}

/* ================================================================
 * 分区支持
 * ================================================================ */

static inline int partition_check(blkdev_partition_t *part, uint32_t block)
{
    if (block >= part->blkdev.block_count)
        return -EINVAL;
    return 0;
}

static int partition_read(void *priv, uint32_t block, uint32_t off,
                          void *buf, uint32_t size)
{
    blkdev_partition_t *part = (blkdev_partition_t *)priv;
    int ret = partition_check(part, block);
    if (ret < 0) return ret;
    return blkdev_read(part->parent, part->start_block + block, off, buf, size);
}

static int partition_write(void *priv, uint32_t block, uint32_t off,
                           const void *buf, uint32_t size)
{
    blkdev_partition_t *part = (blkdev_partition_t *)priv;
    int ret = partition_check(part, block);
    if (ret < 0) return ret;
    return blkdev_write(part->parent, part->start_block + block, off, buf, size);
}

static int partition_erase(void *priv, uint32_t block)
{
    blkdev_partition_t *part = (blkdev_partition_t *)priv;
    int ret = partition_check(part, block);
    if (ret < 0) return ret;
    return blkdev_erase(part->parent, part->start_block + block);
}

static int partition_sync(void *priv)
{
    blkdev_partition_t *part = (blkdev_partition_t *)priv;
    if (part->parent->ops && part->parent->ops->sync)
        return blkdev_sync(part->parent);
    return 0;
}

static int partition_ioctl(void *priv, int cmd, void *arg)
{
    blkdev_partition_t *part = (blkdev_partition_t *)priv;
    if (part->parent->ops && part->parent->ops->ioctl)
        return blkdev_ioctl(part->parent, cmd, arg);
    return -ENOSYS;
}

static const blkdev_ops_t partition_ops = {
    .read  = partition_read,
    .write = partition_write,
    .erase = partition_erase,
    .sync  = partition_sync,
    .ioctl = partition_ioctl,
};

int blkdev_partition_create(blkdev_t *parent, const char *name,
                             uint32_t start_block, uint32_t block_count,
                             blkdev_partition_t *part)
{
    if (!parent || !name || !part)
        return -EINVAL;

    if (start_block + block_count > parent->block_count)
        return -EINVAL;

    part->blkdev.name         = name;
    part->blkdev.priv         = part;
    part->blkdev.ops          = &partition_ops;
    part->blkdev.block_size   = parent->block_size;
    part->blkdev.block_count  = block_count;
    part->blkdev.read_size    = parent->read_size;
    part->blkdev.write_size   = parent->write_size;
    part->blkdev.is_partition = 1;

    part->parent      = parent;
    part->start_block = start_block;

    return blkdev_register(&part->blkdev);
}
