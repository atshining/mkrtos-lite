/**
 * @file blkdev.h
 * @author ATShining (1358745329@qq.com)
 * @brief 块设备驱动框架 — 极简块设备抽象层
 * @version 0.3
 * @date 2026-06-16
 *
 * @copyright Copyright (c) 2026
 *
 * 线程安全：
 * - 全局链表由 blkdev_list_lock 保护
 * - mk_blkdev_find 返回时 ref+1，调用者必须 mk_blkdev_put
 * - mk_blkdev_foreach 回调内 ref 由 foreach 持有（出回调后释放）
 * - 设备删除时等待 ref 归零
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <mutex.h>
#include <util.h>
#include <ref.h>

typedef struct mk_blkdev_ops
{
    int (*read)(void *priv, uint32_t block, uint32_t off,
                void *buf, uint32_t size);
    int (*write)(void *priv, uint32_t block, uint32_t off,
                 const void *buf, uint32_t size);
    int (*erase)(void *priv, uint32_t block);
    int (*sync)(void *priv);
    int (*ioctl)(void *priv, int cmd, void *arg);
} mk_blkdev_ops_t;

typedef struct mk_blkdev
{
    mk_slist_head_t node;
    const char *name;
    void *priv;
    const mk_blkdev_ops_t *ops;
    uint32_t block_size;
    uint32_t block_count;
    uint32_t read_size;
    uint32_t write_size;
    mk_mutex_t lock;
    uint8_t  is_partition;
    mk_ref_counter_t ref;           /* 引用计数 */
} mk_blkdev_t;

typedef struct mk_blkdev_partition
{
    mk_blkdev_t blkdev;
    mk_blkdev_t *parent;
    uint32_t start_block;
} mk_blkdev_partition_t;

typedef int (*mk_blkdev_foreach_cb_t)(mk_blkdev_t *dev, void *arg);

/* ================================================================
 * API
 * ================================================================ */

/** @brief 注册块设备（ref 初始化为 0） */
int mk_blkdev_register(mk_blkdev_t *dev);

/**
 * @brief 按名称查找并增加引用计数
 *
 * 返回时 ref+1，调用者用完后必须 mk_blkdev_put(dev)。
 */
mk_blkdev_t *mk_blkdev_find(const char *name);

/** @brief 归还引用计数 */
void mk_blkdev_put(mk_blkdev_t *dev);

/**
 * @brief 遍历所有块设备（内部持列表锁）
 *
 * 回调内设备有效，回调返回后 ref 由 foreach 管理。
 * 若回调需要长期持有设备，应在回调内调用 mk_blkdev_find 获取独立引用。
 */
int mk_blkdev_foreach(mk_blkdev_foreach_cb_t cb, void *arg);

int mk_blkdev_read(mk_blkdev_t *dev, uint32_t block, uint32_t off,
                void *buf, uint32_t size);
int mk_blkdev_write(mk_blkdev_t *dev, uint32_t block, uint32_t off,
                 const void *buf, uint32_t size);
int mk_blkdev_erase(mk_blkdev_t *dev, uint32_t block);
int mk_blkdev_sync(mk_blkdev_t *dev);
int mk_blkdev_ioctl(mk_blkdev_t *dev, int cmd, void *arg);

int mk_blkdev_partition_create(mk_blkdev_t *parent, const char *name,
                             uint32_t start_block, uint32_t block_count,
                             mk_blkdev_partition_t *part);
void mk_blkdev_unregister(mk_blkdev_t *dev);
void mk_blkdev_partition_destroy(mk_blkdev_partition_t *part);

static inline mk_blkdev_t *blkdev_parent(mk_blkdev_t *dev)
{
    if (dev->is_partition)
        return ((mk_blkdev_partition_t *)dev)->parent;
    return dev;
}

/* ================================================================
 * 标准 IOCTL 命令
 * ================================================================ */

#define MK_BLKDEV_IOC_GET_GEOM      0x01  /* 获取设备几何信息 */
#define MK_BLKDEV_IOC_SET_START     0x02  /* 设置起始逻辑块 */
#define MK_BLKDEV_IOC_GET_BASE_ADDR 0x03  /* 获取设备内存映射基地址 */

/** @brief 块设备几何信息 */
typedef struct mk_blkdev_geom {
    uint32_t block_size;
    uint32_t block_count;
    uint32_t read_size;
    uint32_t write_size;
} mk_blkdev_geom_t;
