/**
 * @file disp_core.c
 * @author ATShining (1358745329@qq.com)
 * @brief 显示子系统核心实现 — 帧缓冲管理、chardev 集成、脏矩形追踪
 * @version 0.1
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2024-2026
 *
 */
#include <disp_core.h>
#include <err.h>
#include <string.h>
#include <poll.h>
#include <auto_call.h>

/**
 * @brief 全局显示设备链表
 */
static slist_head_t disp_dev_list = SLIST_HEAD_INIT(disp_dev_list);

/* ================================================================
 * Chardev 操作前向声明
 * ================================================================ */

static int  disp_chardev_open(void *priv, int flags);
static int  disp_chardev_close(void *priv);
static int  disp_chardev_write(void *priv, const uint8_t *buf,
                               size_t len, int flags);
static int  disp_chardev_read(void *priv, uint8_t *buf, size_t len,
                              int flags);
static int  disp_chardev_ioctl(void *priv, int cmd, void *arg);
static int  disp_chardev_poll(void *priv, int events);

/**
 * @brief 显示 chardev 操作接口表（所有显示设备共享）
 */
static const chardev_ops_t disp_chardev_ops = {
    .open  = disp_chardev_open,
    .close = disp_chardev_close,
    .write = disp_chardev_write,
    .read  = disp_chardev_read,
    .ioctl = disp_chardev_ioctl,
    .poll  = disp_chardev_poll,
};

/* ================================================================
 * 脏矩形辅助函数
 * ================================================================ */

/**
 * @brief 将字节偏移范围转换为像素坐标并扩展脏矩形
 *
 * SSD0323: 4 bpp, 每字节含 2 个水平相邻像素。
 * 字节 N → 像素 (2*N % width, 2*N / width)
 *
 * @param dev    显示设备
 * @param start  起始字节偏移
 * @param end    结束字节偏移 (包含)
 */
static void disp_dirty_expand(disp_dev_t *dev, uint32_t start, uint32_t end)
{
    uint16_t x1, y1, x2, y2;
    uint16_t w = dev->info.width;

    if (end >= dev->info.fb_size)
    {
        end = dev->info.fb_size - 1;
    }
    if (start > end)
    {
        return;
    }

    /* 字节 → 像素坐标 (4bpp: 每字节 2 像素) */
    x1 = (uint16_t)((start * 2) % w);
    y1 = (uint16_t)((start * 2) / w);
    x2 = (uint16_t)((end * 2 + 1) % w);
    y2 = (uint16_t)((end * 2 + 1) / w);

    /* 确保 y1 <= y2 */
    if (y1 > y2)
    {
        uint16_t tmp = y1; y1 = y2; y2 = tmp;
    }

    if (!dev->dirty_valid)
    {
        dev->dirty.x1 = x1;
        dev->dirty.y1 = y1;
        dev->dirty.x2 = x2;
        dev->dirty.y2 = y2;
        dev->dirty_valid = TRUE;
    }
    else
    {
        if (x1 < dev->dirty.x1) dev->dirty.x1 = x1;
        if (y1 < dev->dirty.y1) dev->dirty.y1 = y1;
        if (x2 > dev->dirty.x2) dev->dirty.x2 = x2;
        if (y2 > dev->dirty.y2) dev->dirty.y2 = y2;
    }
}

/**
 * @brief 重置脏矩形
 */
static void disp_dirty_reset(disp_dev_t *dev)
{
    dev->dirty_valid = FALSE;
    dev->dirty.x1 = dev->info.width - 1;
    dev->dirty.y1 = dev->info.height - 1;
    dev->dirty.x2 = 0;
    dev->dirty.y2 = 0;
}

/* ================================================================
 * 设备注册与查找
 * ================================================================ */

int disp_dev_register(disp_dev_t *dev)
{
    disp_dev_t *exist;

    if (!dev || !dev->name || !dev->fb || !dev->ops)
    {
        return -EINVAL;
    }

    /* 检查重名 */
    slist_foreach(exist, &disp_dev_list, node)
    {
        if (exist->name && dev->name &&
            strcmp(exist->name, dev->name) == 0)
        {
            return -EEXIST;
        }
    }

    /* 初始化同步对象 */
    spinlock_init(&dev->lock);

    /* 初始化脏矩形 */
    disp_dirty_reset(dev);

    /* 初始化写入位置 */
    dev->write_pos = 0;

    /* 设置并注册内嵌 chardev */
    dev->dev.name = dev->name;
    dev->dev.priv = dev;
    dev->dev.ops  = &disp_chardev_ops;

    int ret = chardev_register(&dev->dev);
    if (ret < 0)
    {
        return ret;
    }

    /* 加入全局链表 */
    slist_add_append(&dev->node, &disp_dev_list);

    return 0;
}

disp_dev_t *disp_dev_find(const char *name)
{
    disp_dev_t *dev;

    if (!name)
    {
        return NULL;
    }

    slist_foreach(dev, &disp_dev_list, node)
    {
        if (dev->name && strcmp(dev->name, name) == 0)
        {
            return dev;
        }
    }

    return NULL;
}

/* ================================================================
 * Chardev 操作实现
 * ================================================================ */

static int disp_chardev_open(void *priv, int flags)
{
    disp_dev_t *dev = (disp_dev_t *)priv;
    (void)flags;

    if (!dev)
    {
        return -EINVAL;
    }

    /* 重置写入位置 */
    dev->write_pos = 0;

    return 0;
}

static int disp_chardev_close(void *priv)
{
    (void)priv;
    return 0;
}

static int disp_chardev_write(void *priv, const uint8_t *buf,
                              size_t len, int flags)
{
    disp_dev_t *dev = (disp_dev_t *)priv;
    size_t remaining;
    uint32_t pos;

    (void)flags;

    if (!dev || !buf || len == 0)
    {
        return -EINVAL;
    }

    pos = dev->write_pos;
    if (pos >= dev->info.fb_size)
    {
        return -ENOSPC;
    }

    remaining = dev->info.fb_size - pos;
    if (len > remaining)
    {
        len = remaining;
    }

    memcpy(dev->fb + pos, buf, len);

    /* 扩展脏矩形 */
    disp_dirty_expand(dev, pos, pos + (uint32_t)len - 1);

    /* 推进写入位置 */
    dev->write_pos = pos + (uint32_t)len;
    if (dev->write_pos >= dev->info.fb_size)
    {
        dev->write_pos = 0; /* 回绕 */
    }

    return (int)len;
}

static int disp_chardev_read(void *priv, uint8_t *buf, size_t len,
                             int flags)
{
    disp_dev_t *dev = (disp_dev_t *)priv;
    size_t remaining;
    uint32_t pos;

    (void)flags;

    if (!dev || !buf || len == 0)
    {
        return -EINVAL;
    }

    pos = dev->write_pos;
    if (pos >= dev->info.fb_size)
    {
        return 0;
    }

    remaining = dev->info.fb_size - pos;
    if (len > remaining)
    {
        len = remaining;
    }

    memcpy(buf, dev->fb + pos, len);
    dev->write_pos = pos + (uint32_t)len;
    if (dev->write_pos >= dev->info.fb_size)
    {
        dev->write_pos = 0;
    }

    return (int)len;
}

static int disp_chardev_ioctl(void *priv, int cmd, void *arg)
{
    disp_dev_t *dev = (disp_dev_t *)priv;
    int ret = 0;
    mword_t s;

    if (!dev)
    {
        return -EINVAL;
    }

    s = spinlock_lock(&dev->lock);

    switch (cmd)
    {
    case DISP_IOC_GET_INFO:
        if (!arg)
        {
            ret = -EINVAL;
            break;
        }
        memcpy(arg, &dev->info, sizeof(disp_info_t));
        break;

    case DISP_IOC_SEEK:
        if (!arg)
        {
            ret = -EINVAL;
            break;
        }
        {
            uint32_t new_pos = *(const uint32_t *)arg;
            if (new_pos >= dev->info.fb_size)
            {
                ret = -EINVAL;
                break;
            }
            dev->write_pos = new_pos;
        }
        break;

    case DISP_IOC_FLUSH:
        if (dev->dirty_valid && dev->ops && dev->ops->flush)
        {
            ret = dev->ops->flush(dev, &dev->dirty);
            disp_dirty_reset(dev);
        }
        break;

    case DISP_IOC_FLUSH_ALL:
        if (dev->ops && dev->ops->flush)
        {
            ret = dev->ops->flush(dev, NULL);
            disp_dirty_reset(dev);
        }
        break;

    case DISP_IOC_CLEAR:
        memset(dev->fb, 0x00, dev->info.fb_size);
        /* 设置脏矩形为全屏 */
        dev->dirty.x1 = 0;
        dev->dirty.y1 = 0;
        dev->dirty.x2 = dev->info.width - 1;
        dev->dirty.y2 = dev->info.height - 1;
        dev->dirty_valid = TRUE;
        if (dev->ops && dev->ops->flush)
        {
            ret = dev->ops->flush(dev, NULL);
            disp_dirty_reset(dev);
        }
        break;

    default:
        ret = -ENOSYS;
        break;
    }

    spinlock_set(&dev->lock, s);
    return ret;
}

static int disp_chardev_poll(void *priv, int events)
{
    (void)priv;

    /* 帧缓冲始终可读写 */
    int revents = 0;
    if (events & POLLIN)  revents |= POLLIN;
    if (events & POLLOUT) revents |= POLLOUT;

    return revents;
}

/* ================================================================
 * 子系统初始化
 * ================================================================ */

static void disp_core_init(void)
{
    /* 核心层自身无需特殊初始化，设备由驱动层注册 */
}

INIT_ONBOOT(disp_core_init);
