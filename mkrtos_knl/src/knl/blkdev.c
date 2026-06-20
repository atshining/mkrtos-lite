/**
 * @file blkdev.c
 * @author ATShining (1358745329@qq.com)
 * @brief 块设备驱动框架实现 — 引用计数 + 全局链表锁
 * @version 0.3
 * @date 2026-06-16
 *
 * @copyright Copyright (c) 2026
 *
 * 引用计数规则：
 * - blkdev_register → ref=0（设备存在但不被持有）
 * - blkdev_find     → ref++（调用者持有引用），须 blkdev_put
 * - blkdev_put      → ref--，ref==0 时若已标记删除则释放
 * - blkdev_foreach  → 回调期间临时持有 ref，出回调释放
 */
#include <blkdev.h>
#include <string.h>
#include <err.h>
#include <mutex.h>
#include <kmem.h>
#include <auto_call.h>

/* ================================================================
 * 全局链表 + 锁
 * ================================================================ */

static slist_head_t blkdev_list = SLIST_HEAD_INIT(blkdev_list);
static mutex_t      blkdev_list_lock;

static void blkdev_list_init(void)
{
    mutex_init(&blkdev_list_lock);
}
INIT_LOW_HARD(blkdev_list_init);

/* ================================================================
 * 注册
 * ================================================================ */

int blkdev_register(blkdev_t *dev)
{
    blkdev_t *exist;

    if (!dev || !dev->name)
        return -EINVAL;

    mutex_lock(&blkdev_list_lock);

    slist_foreach(exist, &blkdev_list, node)
    {
        if (exist->name && strcmp(exist->name, dev->name) == 0)
        {
            mutex_unlock(&blkdev_list_lock);
            return -EEXIST;
        }
    }

    mutex_init(&dev->lock);
    ref_counter_init(&dev->ref);
    INIT_SLIST_HEAD(&dev->node);
    slist_add_append(&blkdev_list, &dev->node);

    mutex_unlock(&blkdev_list_lock);
    return 0;
}

/* ================================================================
 * 查找（返回时 ref++）
 * ================================================================ */

blkdev_t *blkdev_find(const char *name)
{
    blkdev_t *dev;

    if (!name) return NULL;

    mutex_lock(&blkdev_list_lock);

    slist_foreach(dev, &blkdev_list, node)
    {
        if (dev->name && strcmp(dev->name, name) == 0)
        {
            ref_counter_inc(&dev->ref);
            mutex_unlock(&blkdev_list_lock);
            return dev;
        }
    }

    mutex_unlock(&blkdev_list_lock);
    return NULL;
}

/* ================================================================
 * 归还引用
 * ================================================================ */

void blkdev_put(blkdev_t *dev)
{

    if (!dev) return;

    mutex_lock(&blkdev_list_lock);
    ref_counter_dec(&dev->ref);
    mutex_unlock(&blkdev_list_lock);
}

/* ================================================================
 * 遍历（回调期间临时持有 ref）
 * ================================================================ */

int blkdev_foreach(blkdev_foreach_cb_t cb, void *arg)
{
    blkdev_t *dev;
    int ret = 0;

    if (!cb) return -EINVAL;

    mutex_lock(&blkdev_list_lock);

    slist_foreach(dev, &blkdev_list, node)
    {
        ref_counter_inc(&dev->ref);
        mutex_unlock(&blkdev_list_lock);  /* I/O 期间释放列表锁 */

        ret = cb(dev, arg);

        mutex_lock(&blkdev_list_lock);
        ref_counter_dec(&dev->ref);
        if (ret != 0) break;
    }

    mutex_unlock(&blkdev_list_lock);
    return ret;
}

/* ================================================================
 * 基本 I/O 操作（设备锁）
 * ================================================================ */

int blkdev_read(blkdev_t *dev, uint32_t block, uint32_t off,
                void *buf, uint32_t size)
{
    int ret;

    if (!dev || !dev->ops || !dev->ops->read || !buf)
        return -EINVAL;

    mutex_lock(&dev->lock);
    ret = dev->ops->read(dev->priv, block, off, buf, size);
    mutex_unlock(&dev->lock);
    return ret;
}

int blkdev_write(blkdev_t *dev, uint32_t block, uint32_t off,
                 const void *buf, uint32_t size)
{
    int ret;

    if (!dev || !dev->ops || !dev->ops->write || !buf)
        return -EINVAL;

    mutex_lock(&dev->lock);
    ret = dev->ops->write(dev->priv, block, off, buf, size);
    mutex_unlock(&dev->lock);
    return ret;
}

int blkdev_erase(blkdev_t *dev, uint32_t block)
{
    int ret;

    if (!dev || !dev->ops || !dev->ops->erase)
        return -EINVAL;

    mutex_lock(&dev->lock);
    ret = dev->ops->erase(dev->priv, block);
    mutex_unlock(&dev->lock);
    return ret;
}

int blkdev_sync(blkdev_t *dev)
{
    int ret;

    if (!dev || !dev->ops || !dev->ops->sync)
        return -EINVAL;

    mutex_lock(&dev->lock);
    ret = dev->ops->sync(dev->priv);
    mutex_unlock(&dev->lock);
    return ret;
}

int blkdev_ioctl(blkdev_t *dev, int cmd, void *arg)
{
    int ret;

    if (!dev || !dev->ops || !dev->ops->ioctl)
        return -EINVAL;

    mutex_lock(&dev->lock);
    ret = dev->ops->ioctl(dev->priv, cmd, arg);
    mutex_unlock(&dev->lock);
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

    switch (cmd)
    {
    case BLKDEV_IOC_GET_BASE_ADDR:
    {
        int ret;
        uint32_t parent_addr;

        if (!arg)
            return -EINVAL;
        if (!part->parent->ops || !part->parent->ops->ioctl)
            return -ENOSYS;

        ret = blkdev_ioctl(part->parent, cmd, &parent_addr);
        if (ret < 0)
            return ret;

        *(uint32_t *)arg = parent_addr + part->start_block * part->blkdev.block_size;
        return 0;
    }

    case BLKDEV_IOC_GET_GEOM:
    {
        blkdev_geom_t *geom = (blkdev_geom_t *)arg;

        if (!arg)
            return -EINVAL;

        geom->block_size = part->blkdev.block_size;
        geom->block_count = part->blkdev.block_count;
        geom->read_size  = part->blkdev.read_size;
        geom->write_size = part->blkdev.write_size;
        return 0;
    }

    case BLKDEV_IOC_SET_START:
        /* 分区不支持 SET_START，避免意外修改父设备 */
        return -ENOTSUP;

    default:
        /* 其他命令转发给父设备 */
        if (part->parent->ops && part->parent->ops->ioctl)
            return blkdev_ioctl(part->parent, cmd, arg);
        return -ENOSYS;
    }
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

/**
 * @brief 从全局链表注销块设备
 *
 * 仅移除链表节点，不释放设备内存本身。
 * 调用者负责确保设备未被引用且释放其内存。
 */
void blkdev_unregister(blkdev_t *dev)
{
    if (!dev || !dev->name)
        return;

    mutex_lock(&blkdev_list_lock);
    slist_del(&dev->node);
    mutex_unlock(&blkdev_list_lock);
}

/**
 * @brief 销毁通过 kmem_alloc 创建的分区设备
 */
void blkdev_partition_destroy(blkdev_partition_t *part)
{
    if (!part)
        return;

    blkdev_unregister(&part->blkdev);
    kmem_free(part);
}
