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
 * - mk_blkdev_register → ref=0（设备存在但不被持有）
 * - mk_blkdev_find     → ref++（调用者持有引用），须 mk_blkdev_put
 * - mk_blkdev_put      → ref--，ref==0 时若已标记删除则释放
 * - mk_blkdev_foreach  → 回调期间临时持有 ref，出回调释放
 */
#include <blkdev.h>
#include <string.h>
#include <err.h>
#include <mutex.h>
#include <kmem.h>
#include <export_sym.h>
#include <auto_call.h>

/* ================================================================
 * 全局链表 + 锁
 * ================================================================ */

static mk_slist_head_t blkdev_list = SLIST_HEAD_INIT(blkdev_list);
static mk_mutex_t      blkdev_list_lock;

static void blkdev_list_init(void)
{
    mk_mutex_init(&blkdev_list_lock);
}
MK_INIT_LOW_HARD(blkdev_list_init);

/* ================================================================
 * 注册
 * ================================================================ */

int mk_blkdev_register(mk_blkdev_t *dev)
{
    mk_blkdev_t *exist;

    if (!dev || !dev->name)
        return -EINVAL;

    mk_mutex_lock(&blkdev_list_lock);

    mk_slist_foreach(exist, &blkdev_list, node)
    {
        if (exist->name && strcmp(exist->name, dev->name) == 0)
        {
            mk_mutex_unlock(&blkdev_list_lock);
            return -EEXIST;
        }
    }

    mk_mutex_init(&dev->lock);
    mk_ref_counter_init(&dev->ref);
    INIT_SLIST_HEAD(&dev->node);
    mk_slist_add_append(&blkdev_list, &dev->node);

    mk_mutex_unlock(&blkdev_list_lock);
    return 0;
}

/* ================================================================
 * 查找（返回时 ref++）
 * ================================================================ */

mk_blkdev_t *mk_blkdev_find(const char *name)
{
    mk_blkdev_t *dev;

    if (!name) return NULL;

    mk_mutex_lock(&blkdev_list_lock);

    mk_slist_foreach(dev, &blkdev_list, node)
    {
        if (dev->name && strcmp(dev->name, name) == 0)
        {
            mk_ref_counter_inc(&dev->ref);
            mk_mutex_unlock(&blkdev_list_lock);
            return dev;
        }
    }

    mk_mutex_unlock(&blkdev_list_lock);
    return NULL;
}

/* ================================================================
 * 归还引用
 * ================================================================ */

void mk_blkdev_put(mk_blkdev_t *dev)
{

    if (!dev) return;

    mk_mutex_lock(&blkdev_list_lock);
    mk_ref_counter_dec(&dev->ref);
    mk_mutex_unlock(&blkdev_list_lock);
}

/* ================================================================
 * 遍历（回调期间临时持有 ref）
 * ================================================================ */

int mk_blkdev_foreach(mk_blkdev_foreach_cb_t cb, void *arg)
{
    mk_blkdev_t *dev;
    int ret = 0;

    if (!cb) return -EINVAL;

    mk_mutex_lock(&blkdev_list_lock);

    mk_slist_foreach(dev, &blkdev_list, node)
    {
        mk_ref_counter_inc(&dev->ref);
        mk_mutex_unlock(&blkdev_list_lock);  /* I/O 期间释放列表锁 */

        ret = cb(dev, arg);

        mk_mutex_lock(&blkdev_list_lock);
        mk_ref_counter_dec(&dev->ref);
        if (ret != 0) break;
    }

    mk_mutex_unlock(&blkdev_list_lock);
    return ret;
}

/* ================================================================
 * 基本 I/O 操作（设备锁）
 * ================================================================ */

int mk_blkdev_read(mk_blkdev_t *dev, uint32_t block, uint32_t off,
                void *buf, uint32_t size)
{
    int ret;

    if (!dev || !dev->ops || !dev->ops->read || !buf)
        return -EINVAL;

    mk_mutex_lock(&dev->lock);
    ret = dev->ops->read(dev->priv, block, off, buf, size);
    mk_mutex_unlock(&dev->lock);
    return ret;
}

int mk_blkdev_write(mk_blkdev_t *dev, uint32_t block, uint32_t off,
                 const void *buf, uint32_t size)
{
    int ret;

    if (!dev || !dev->ops || !dev->ops->write || !buf)
        return -EINVAL;

    mk_mutex_lock(&dev->lock);
    ret = dev->ops->write(dev->priv, block, off, buf, size);
    mk_mutex_unlock(&dev->lock);
    return ret;
}

int mk_blkdev_erase(mk_blkdev_t *dev, uint32_t block)
{
    int ret;

    if (!dev || !dev->ops || !dev->ops->erase)
        return -EINVAL;

    mk_mutex_lock(&dev->lock);
    ret = dev->ops->erase(dev->priv, block);
    mk_mutex_unlock(&dev->lock);
    return ret;
}

int mk_blkdev_sync(mk_blkdev_t *dev)
{
    int ret;

    if (!dev || !dev->ops || !dev->ops->sync)
        return -EINVAL;

    mk_mutex_lock(&dev->lock);
    ret = dev->ops->sync(dev->priv);
    mk_mutex_unlock(&dev->lock);
    return ret;
}

int mk_blkdev_ioctl(mk_blkdev_t *dev, int cmd, void *arg)
{
    int ret;

    if (!dev || !dev->ops || !dev->ops->ioctl)
        return -EINVAL;

    mk_mutex_lock(&dev->lock);
    ret = dev->ops->ioctl(dev->priv, cmd, arg);
    mk_mutex_unlock(&dev->lock);
    return ret;
}

/* ================================================================
 * 分区支持
 * ================================================================ */

static inline int partition_check(mk_blkdev_partition_t *part, uint32_t block)
{
    if (block >= part->blkdev.block_count)
        return -EINVAL;
    return 0;
}

static int partition_read(void *priv, uint32_t block, uint32_t off,
                          void *buf, uint32_t size)
{
    mk_blkdev_partition_t *part = (mk_blkdev_partition_t *)priv;
    int ret = partition_check(part, block);
    if (ret < 0) return ret;
    return mk_blkdev_read(part->parent, part->start_block + block, off, buf, size);
}

static int partition_write(void *priv, uint32_t block, uint32_t off,
                           const void *buf, uint32_t size)
{
    mk_blkdev_partition_t *part = (mk_blkdev_partition_t *)priv;
    int ret = partition_check(part, block);
    if (ret < 0) return ret;
    return mk_blkdev_write(part->parent, part->start_block + block, off, buf, size);
}

static int partition_erase(void *priv, uint32_t block)
{
    mk_blkdev_partition_t *part = (mk_blkdev_partition_t *)priv;
    int ret = partition_check(part, block);
    if (ret < 0) return ret;
    return mk_blkdev_erase(part->parent, part->start_block + block);
}

static int partition_sync(void *priv)
{
    mk_blkdev_partition_t *part = (mk_blkdev_partition_t *)priv;
    if (part->parent->ops && part->parent->ops->sync)
        return mk_blkdev_sync(part->parent);
    return 0;
}

static int partition_ioctl(void *priv, int cmd, void *arg)
{
    mk_blkdev_partition_t *part = (mk_blkdev_partition_t *)priv;

    switch (cmd)
    {
    case MK_BLKDEV_IOC_GET_BASE_ADDR:
    {
        int ret;
        uint32_t parent_addr;

        if (!arg)
            return -EINVAL;
        if (!part->parent->ops || !part->parent->ops->ioctl)
            return -ENOSYS;

        ret = mk_blkdev_ioctl(part->parent, cmd, &parent_addr);
        if (ret < 0)
            return ret;

        *(uint32_t *)arg = parent_addr + part->start_block * part->blkdev.block_size;
        return 0;
    }

    case MK_BLKDEV_IOC_GET_GEOM:
    {
        mk_blkdev_geom_t *geom = (mk_blkdev_geom_t *)arg;

        if (!arg)
            return -EINVAL;

        geom->block_size = part->blkdev.block_size;
        geom->block_count = part->blkdev.block_count;
        geom->read_size  = part->blkdev.read_size;
        geom->write_size = part->blkdev.write_size;
        return 0;
    }

    case MK_BLKDEV_IOC_SET_START:
        /* 分区不支持 SET_START，避免意外修改父设备 */
        return -ENOTSUP;

    default:
        /* 其他命令转发给父设备 */
        if (part->parent->ops && part->parent->ops->ioctl)
            return mk_blkdev_ioctl(part->parent, cmd, arg);
        return -ENOSYS;
    }
}

static const mk_blkdev_ops_t partition_ops = {
    .read  = partition_read,
    .write = partition_write,
    .erase = partition_erase,
    .sync  = partition_sync,
    .ioctl = partition_ioctl,
};

int mk_blkdev_partition_create(mk_blkdev_t *parent, const char *name,
                             uint32_t start_block, uint32_t block_count,
                             mk_blkdev_partition_t *part)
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

    return mk_blkdev_register(&part->blkdev);
}

/**
 * @brief 从全局链表注销块设备
 *
 * 仅移除链表节点，不释放设备内存本身。
 * 调用者负责确保设备未被引用且释放其内存。
 */
void mk_blkdev_unregister(mk_blkdev_t *dev)
{
    if (!dev || !dev->name)
        return;

    mk_mutex_lock(&blkdev_list_lock);
    mk_slist_del(&dev->node);
    mk_mutex_unlock(&blkdev_list_lock);
}

/**
 * @brief 销毁通过 mk_kmem_alloc 创建的分区设备
 */
void mk_blkdev_partition_destroy(mk_blkdev_partition_t *part)
{
    if (!part)
        return;

    mk_blkdev_unregister(&part->blkdev);
    mk_kmem_free(part);
}

MK_EXPORT_SYMBOL(mk_blkdev_register);
MK_EXPORT_SYMBOL(mk_blkdev_unregister);
MK_EXPORT_SYMBOL(mk_blkdev_find);
MK_EXPORT_SYMBOL(mk_blkdev_read);
MK_EXPORT_SYMBOL(mk_blkdev_write);
MK_EXPORT_SYMBOL(mk_blkdev_erase);
MK_EXPORT_SYMBOL(mk_blkdev_ioctl);
MK_EXPORT_SYMBOL(mk_blkdev_sync);
MK_EXPORT_SYMBOL(mk_blkdev_partition_create);
MK_EXPORT_SYMBOL(mk_blkdev_partition_destroy);
