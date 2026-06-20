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
 * - blkdev_find 返回时 ref+1，调用者必须 blkdev_put
 * - blkdev_foreach 回调内 ref 由 foreach 持有（出回调后释放）
 * - 设备删除时等待 ref 归零
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <mutex.h>
#include <util.h>
#include <ref.h>

typedef struct blkdev_ops
{
    int (*read)(void *priv, uint32_t block, uint32_t off,
                void *buf, uint32_t size);
    int (*write)(void *priv, uint32_t block, uint32_t off,
                 const void *buf, uint32_t size);
    int (*erase)(void *priv, uint32_t block);
    int (*sync)(void *priv);
    int (*ioctl)(void *priv, int cmd, void *arg);
} blkdev_ops_t;

typedef struct blkdev
{
    slist_head_t node;
    const char *name;
    void *priv;
    const blkdev_ops_t *ops;
    uint32_t block_size;
    uint32_t block_count;
    uint32_t read_size;
    uint32_t write_size;
    mutex_t lock;
    uint8_t  is_partition;
    ref_counter_t ref;           /* 引用计数 */
} blkdev_t;

typedef struct blkdev_partition
{
    blkdev_t blkdev;
    blkdev_t *parent;
    uint32_t start_block;
} blkdev_partition_t;

typedef int (*blkdev_foreach_cb_t)(blkdev_t *dev, void *arg);

/* ================================================================
 * API
 * ================================================================ */

/** @brief 注册块设备（ref 初始化为 0） */
int blkdev_register(blkdev_t *dev);

/**
 * @brief 按名称查找并增加引用计数
 *
 * 返回时 ref+1，调用者用完后必须 blkdev_put(dev)。
 */
blkdev_t *blkdev_find(const char *name);

/** @brief 归还引用计数 */
void blkdev_put(blkdev_t *dev);

/**
 * @brief 遍历所有块设备（内部持列表锁）
 *
 * 回调内设备有效，回调返回后 ref 由 foreach 管理。
 * 若回调需要长期持有设备，应在回调内调用 blkdev_find 获取独立引用。
 */
int blkdev_foreach(blkdev_foreach_cb_t cb, void *arg);

int blkdev_read(blkdev_t *dev, uint32_t block, uint32_t off,
                void *buf, uint32_t size);
int blkdev_write(blkdev_t *dev, uint32_t block, uint32_t off,
                 const void *buf, uint32_t size);
int blkdev_erase(blkdev_t *dev, uint32_t block);
int blkdev_sync(blkdev_t *dev);
int blkdev_ioctl(blkdev_t *dev, int cmd, void *arg);

int blkdev_partition_create(blkdev_t *parent, const char *name,
                             uint32_t start_block, uint32_t block_count,
                             blkdev_partition_t *part);
void blkdev_unregister(blkdev_t *dev);
void blkdev_partition_destroy(blkdev_partition_t *part);

static inline blkdev_t *blkdev_parent(blkdev_t *dev)
{
    if (dev->is_partition)
        return ((blkdev_partition_t *)dev)->parent;
    return dev;
}

/* ================================================================
 * 标准 IOCTL 命令
 * ================================================================ */

#define BLKDEV_IOC_GET_GEOM      0x01  /* 获取设备几何信息 */
#define BLKDEV_IOC_SET_START     0x02  /* 设置起始逻辑块 */
#define BLKDEV_IOC_GET_BASE_ADDR 0x03  /* 获取设备内存映射基地址 */

/** @brief 块设备几何信息 */
typedef struct blkdev_geom {
    uint32_t block_size;
    uint32_t block_count;
    uint32_t read_size;
    uint32_t write_size;
} blkdev_geom_t;
