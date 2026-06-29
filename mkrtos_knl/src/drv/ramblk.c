/**
 * @file ramblk.c
 * @author ATShining (1358745329@qq.com)
 * @brief 动态内存 RAM 块设备驱动 — 按需扩展
 * @version 0.2
 * @date 2026-06-16
 *
 * @copyright Copyright (c) 2026
 *
 * 将动态内存池暴露为 /dev/ram0 块设备。
 * - 初始化时内存为 NULL，block_count=0
 * - 写入/擦除时若目标块超出当前范围，自动扩到所需大小
 * - 上限由 CONFIG_RAMBLK_MAX_BLOCKS 控制
 * - 内存只增不减，直至系统复位
 *
 * 使用示例：
 *   mk_blkdev_register(&ram_dev);                // /dev/ram0，初始 block_count=0
 *   mk_vfs_mount_ext("/data", "littlefs", "ram0", 0);  // LittleFS 自动写触发扩展
 */

#include <util.h>
#if IS_ENABLED(CONFIG_DRV_RAMBLK)

#include <blkdev.h>
#include <auto_call.h>
#include <err.h>
#include <string.h>
#include <kmem.h>

/* ================================================================
 * 默认几何参数
 * ================================================================ */

#ifndef CONFIG_RAMBLK_BLOCK_SIZE
#define CONFIG_RAMBLK_BLOCK_SIZE  512
#endif

#ifndef CONFIG_RAMBLK_MAX_BLOCKS
#define CONFIG_RAMBLK_MAX_BLOCKS  64    /* 上限 32KB */
#endif

/* ================================================================
 * 驱动私有数据
 * ================================================================ */

typedef struct ramblk_priv
{
    uint8_t *buf;                /* 数据缓冲区（NULL=未分配） */
    uint32_t allocated_blocks;   /* 已分配的块数 */
    uint32_t block_size;         /* 块大小 */
    uint32_t max_blocks;         /* 上限 */
} ramblk_priv_t;

static ramblk_priv_t ram_priv;

/**
 * @brief 确保能访问 block，不够就扩展
 *
 * @return 0 成功，-ENOMEM 达到上限无法扩展，-EINVAL 越上限
 */
static int ramblk_grow(ramblk_priv_t *rp, uint32_t block)
{
    uint32_t needed;
    uint8_t *new_buf;

    if (block >= rp->max_blocks)
        return -EINVAL;

    if (block < rp->allocated_blocks)
        return 0; /* 已有此块 */

    needed = (block + 1) * rp->block_size;

    if (rp->buf)
    {
        new_buf = mk_kmem_alloc(needed);
        if (!new_buf) return -ENOMEM;

        memcpy(new_buf, rp->buf, rp->allocated_blocks * rp->block_size);
        /* 新区域初始化为擦除态 */
        memset(new_buf + rp->allocated_blocks * rp->block_size,
               0xFF, needed - rp->allocated_blocks * rp->block_size);
        mk_kmem_free(rp->buf);
        rp->buf = new_buf;
    }
    else
    {
        rp->buf = mk_kmem_alloc(needed);
        if (!rp->buf) return -ENOMEM;
        memset(rp->buf, 0xFF, needed); /* 初始化为擦除态 */
    }

    rp->allocated_blocks = block + 1;
    return 0;
}

/* ================================================================
 * blkdev_ops 实现
 * ================================================================ */

static int ramblk_read(void *priv, uint32_t block, uint32_t off,
                        void *buf, uint32_t size)
{
    ramblk_priv_t *rp = (ramblk_priv_t *)priv;

    /* 读未分配区域返回 0xFF */
    if (block >= rp->allocated_blocks)
    {
        if (block >= rp->max_blocks) return -EINVAL;
        memset(buf, 0xFF, size);
        return 0;
    }
    if (off + size > rp->block_size) return -EINVAL;

    memcpy(buf, rp->buf + block * rp->block_size + off, size);
    return 0;
}

static int ramblk_write(void *priv, uint32_t block, uint32_t off,
                         const void *buf, uint32_t size)
{
    ramblk_priv_t *rp = (ramblk_priv_t *)priv;
    int ret;

    if (off + size > rp->block_size) return -EINVAL;

    ret = ramblk_grow(rp, block);
    if (ret < 0) return ret;

    memcpy(rp->buf + block * rp->block_size + off, buf, size);
    return 0;
}

static int ramblk_erase(void *priv, uint32_t block)
{
    ramblk_priv_t *rp = (ramblk_priv_t *)priv;
    int ret;

    ret = ramblk_grow(rp, block);
    if (ret < 0) return ret;

    memset(rp->buf + block * rp->block_size, 0xFF, rp->block_size);
    return 0;
}

static int ramblk_sync(void *priv)
{
    (void)priv;
    return 0;
}

static int ramblk_ioctl(void *priv, int cmd, void *arg)
{
    (void)priv; (void)cmd; (void)arg;
    return -ENOSYS;
}

/* ================================================================
 * blkdev_ops 实例
 * ================================================================ */

static const mk_blkdev_ops_t ramblk_ops = {
    .read  = ramblk_read,
    .write = ramblk_write,
    .erase = ramblk_erase,
    .sync  = ramblk_sync,
    .ioctl = ramblk_ioctl,
};

/* ================================================================
 * mk_blkdev_t 设备实例 — block_count 动态更新
 * ================================================================ */

static mk_blkdev_t ram_dev = {
    .name        = "ram0",
    .priv        = &ram_priv,
    .ops         = &ramblk_ops,
    .block_size  = CONFIG_RAMBLK_BLOCK_SIZE,
    .block_count = CONFIG_RAMBLK_MAX_BLOCKS, /* 上限，LittleFS 需要 > 0 */
    .read_size   = 1,
    .write_size  = 1,
};

/* ================================================================
 * 初始化
 * ================================================================ */

static void ramblk_init(void)
{
    ram_priv.buf             = NULL;
    ram_priv.allocated_blocks = 0;
    ram_dev.block_count = CONFIG_RAMBLK_MAX_BLOCKS;
    ram_priv.block_size      = CONFIG_RAMBLK_BLOCK_SIZE;
    ram_priv.max_blocks      = CONFIG_RAMBLK_MAX_BLOCKS;

    mk_blkdev_register(&ram_dev);
}

/**
 * @brief 释放 ramblk 缓冲区，重置为初始状态
 *
 * 用于测试套件结束后回收按需扩展的内存。
 * 再次写入时 ramblk_grow 会自动重新分配。
 */
void ramblk_reset(void)
{
    if (ram_priv.buf)
    {
        mk_kmem_free(ram_priv.buf);
        ram_priv.buf = NULL;
    }
    ram_priv.allocated_blocks = 0;
}

MK_INIT_ONBOOT(ramblk_init);

#endif /* CONFIG_DRV_RAMBLK */
