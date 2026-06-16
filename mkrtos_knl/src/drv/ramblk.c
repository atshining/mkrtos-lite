/**
 * @file ramblk.c
 * @author ATShining (1358745329@qq.com)
 * @brief 动态内存 RAM 块设备驱动
 * @version 0.1
 * @date 2026-06-16
 *
 * @copyright Copyright (c) 2026
 *
 * 将动态分配的内存池暴露为 /dev/ram0 块设备。
 * 默认不分配内存 — 通过 ioctl BLKDEV_IOC_RAM_PREPARE 按需分配。
 * 分配后内存一直保留，直至系统复位。
 *
 * 用途：作为 LittleFS 的 RAM 后端，提供 /data 目录的持久化存储替代。
 *
 * 使用示例：
 *   blkdev_register(&ram_dev);                // 注册设备（/dev/ram0 可见）
 *   blkdev_ioctl(&ram_dev, IOC_RAM_PREPARE, &size);  // 分配内存
 *   littlefs_mount("/data", "ram0");          // 挂载 LittleFS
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

#ifndef CONFIG_RAMBLK_BLOCK_COUNT
#define CONFIG_RAMBLK_BLOCK_COUNT 64    /* 32KB 默认 */
#endif

/**
 * @brief ioctl: 按需分配内存
 *
 * arg = uint32_t*: [0]=block_count (0=使用默认值)
 */
#define BLKDEV_IOC_RAM_PREPARE  0x10

/* ================================================================
 * 驱动私有数据
 * ================================================================ */

typedef struct ramblk_priv
{
    uint8_t *buf;                /* 数据缓冲区（NULL=未分配） */
    uint32_t buf_size;           /* 缓冲区大小（字节） */
    uint32_t block_size;
    uint32_t block_count;
} ramblk_priv_t;

static ramblk_priv_t ram_priv;

/* ================================================================
 * blkdev_ops 实现
 * ================================================================ */

static int ramblk_read(void *priv, uint32_t block, uint32_t off,
                        void *buf, uint32_t size)
{
    ramblk_priv_t *rp = (ramblk_priv_t *)priv;

    if (!rp->buf) return -EIO;
    if (block >= rp->block_count) return -EINVAL;
    if (off + size > rp->block_size) return -EINVAL;

    memcpy(buf, rp->buf + block * rp->block_size + off, size);
    return 0;
}

static int ramblk_write(void *priv, uint32_t block, uint32_t off,
                         const void *buf, uint32_t size)
{
    ramblk_priv_t *rp = (ramblk_priv_t *)priv;

    if (!rp->buf) return -EIO;
    if (block >= rp->block_count) return -EINVAL;
    if (off + size > rp->block_size) return -EINVAL;

    memcpy(rp->buf + block * rp->block_size + off, buf, size);
    return 0;
}

static int ramblk_erase(void *priv, uint32_t block)
{
    ramblk_priv_t *rp = (ramblk_priv_t *)priv;

    if (!rp->buf) return -EIO;
    if (block >= rp->block_count) return -EINVAL;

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
    ramblk_priv_t *rp = (ramblk_priv_t *)priv;

    switch (cmd)
    {
    case BLKDEV_IOC_RAM_PREPARE:
    {
        uint32_t count = arg ? *(const uint32_t *)arg : 0;
        if (count == 0) count = rp->block_count;

        if (rp->buf)
        {
            /* 已分配 — 仅当请求更大时重新分配 */
            uint32_t needed = count * rp->block_size;
            if (needed > rp->buf_size)
            {
                kmem_free(rp->buf);
                rp->buf = NULL;
            }
            else
            {
                return 0; /* 已有足够空间 */
            }
        }

        rp->buf = kmem_alloc(count * rp->block_size);
        if (!rp->buf) return -ENOMEM;

        rp->buf_size    = count * rp->block_size;
        rp->block_count = count;
        memset(rp->buf, 0xFF, rp->buf_size); /* 初始化为擦除态 */
        return 0;
    }

    default:
        return -ENOSYS;
    }
}

/* ================================================================
 * blkdev_ops 实例
 * ================================================================ */

static const blkdev_ops_t ramblk_ops = {
    .read  = ramblk_read,
    .write = ramblk_write,
    .erase = ramblk_erase,
    .sync  = ramblk_sync,
    .ioctl = ramblk_ioctl,
};

/* ================================================================
 * blkdev_t 设备实例
 * ================================================================ */

static blkdev_t ram_dev = {
    .name        = "ram0",
    .priv        = &ram_priv,
    .ops         = &ramblk_ops,
    .block_size  = CONFIG_RAMBLK_BLOCK_SIZE,
    .block_count = CONFIG_RAMBLK_BLOCK_COUNT,
    .read_size   = 1,
    .write_size  = 1,
};

/* ================================================================
 * 初始化
 * ================================================================ */

static void ramblk_init(void)
{
    ram_priv.buf         = NULL;     /* 默认不分配 */
    ram_priv.buf_size    = 0;
    ram_priv.block_size  = CONFIG_RAMBLK_BLOCK_SIZE;
    ram_priv.block_count = 0;        /* 准备后才设置 */
    ram_dev.block_count  = CONFIG_RAMBLK_BLOCK_COUNT; /* 设备描述用默认值 */

    blkdev_register(&ram_dev);
}

INIT_HIGH_HAD(ramblk_init);

#endif /* CONFIG_DRV_RAMBLK */
