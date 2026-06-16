/**
 * @file blkdev.h
 * @author ATShining (1358745329@qq.com)
 * @brief 块设备驱动框架 — 极简块设备抽象层
 * @version 0.2
 * @date 2026-06-16
 *
 * @copyright Copyright (c) 2026
 *
 * 设计原则：
 * - 无页面缓存，完全透传，LittleFS 自行管理缓存
 * - 全局链表 + 全局自旋锁保护
 * - blkdev_find 内部加锁，返回指针在调用期间有效（设备永不被释放）
 * - 遍历通过 blkdev_foreach 回调，内部持锁保证安全
 * - 分区通过偏移转发实现，零额外缓冲区
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <spinlock.h>
#include <util.h>

/**
 * @brief 块设备操作接口
 */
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

/**
 * @brief 块设备描述符
 */
typedef struct blkdev
{
    slist_head_t node;           /* 全局链表节点 */
    const char *name;            /* 设备名称 */
    void *priv;                  /* 硬件私有数据 */
    const blkdev_ops_t *ops;     /* 操作接口 */
    uint32_t block_size;         /* 块大小 */
    uint32_t block_count;        /* 块总数 */
    uint32_t read_size;          /* 最小读单元 */
    uint32_t write_size;         /* 最小写单元 */
    spinlock_t lock;             /* 设备自旋锁 */
    uint8_t  is_partition;       /* 非零表示分区设备 */
} blkdev_t;

/**
 * @brief Flash 分区
 */
typedef struct blkdev_partition
{
    blkdev_t blkdev;
    blkdev_t *parent;
    uint32_t start_block;
} blkdev_partition_t;

/**
 * @brief 遍历回调 — blkdev_foreach 使用
 *
 * @param dev   当前设备
 * @param arg   用户参数
 * @return int  0 继续遍历，非零停止
 */
typedef int (*blkdev_foreach_cb_t)(blkdev_t *dev, void *arg);

/* ================================================================
 * 块设备框架 API
 * ================================================================ */

/** @brief 注册块设备（内部加锁保护链表） */
int blkdev_register(blkdev_t *dev);

/**
 * @brief 按名称查找块设备（内部加锁保护链表）
 *
 * 返回的指针在调用期间有效（设备永不释放）。
 * 调用者不应对返回指针长期持有——仅用于临时操作。
 */
blkdev_t *blkdev_find(const char *name);

/**
 * @brief 遍历所有块设备（内部持锁，回调在锁内执行）
 *
 * @param cb  回调函数，返回非零停止遍历
 * @param arg 回调参数
 * @return int 最后一个回调的返回值，或 0（遍历完）
 */
int blkdev_foreach(blkdev_foreach_cb_t cb, void *arg);

/* 基本操作（带设备锁） */
int blkdev_read(blkdev_t *dev, uint32_t block, uint32_t off,
                void *buf, uint32_t size);
int blkdev_write(blkdev_t *dev, uint32_t block, uint32_t off,
                 const void *buf, uint32_t size);
int blkdev_erase(blkdev_t *dev, uint32_t block);
int blkdev_sync(blkdev_t *dev);
int blkdev_ioctl(blkdev_t *dev, int cmd, void *arg);

/**
 * @brief 创建 Flash 分区
 */
int blkdev_partition_create(blkdev_t *parent, const char *name,
                             uint32_t start_block, uint32_t block_count,
                             blkdev_partition_t *part);

/** @brief 获取父设备（仅对分区有效），非分区返回自身 */
static inline blkdev_t *blkdev_parent(blkdev_t *dev)
{
    if (dev->is_partition)
    {
        blkdev_partition_t *part = (blkdev_partition_t *)dev;
        return part->parent;
    }
    return dev;
}
