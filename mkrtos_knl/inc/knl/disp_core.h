/**
 * @file disp_core.h
 * @author ATShining (1358745329@qq.com)
 * @brief 显示子系统核心接口 — 帧缓冲抽象、chardev 集成、ioctl 命令
 * @version 0.1
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2024-2026
 *
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <spinlock.h>
#include <chardev.h>
#include <ref.h>

/* ================================================================
 * 脏矩形 (增量刷新追踪)
 * ================================================================ */

/**
 * @brief 脏矩形 — 标记帧缓冲中被修改的区域
 *
 * (x1, y1) 为左上角，(x2, y2) 为右下角（包含）。
 * 所有坐标相对于显示原点 (0, 0)。
 */
typedef struct mk_disp_rect
{
    uint16_t x1;  /**< 左上角 X */
    uint16_t y1;  /**< 左上角 Y */
    uint16_t x2;  /**< 右下角 X (包含) */
    uint16_t y2;  /**< 右下角 Y (包含) */
} mk_disp_rect_t;

/* ================================================================
 * 显示参数
 * ================================================================ */

/**
 * @brief 显示设备固定参数
 */
typedef struct mk_disp_info
{
    uint16_t width;   /**< 显示宽度 (像素) */
    uint16_t height;  /**< 显示高度 (像素) */
    uint8_t  bpp;     /**< 每像素位数 */
    uint32_t fb_size; /**< 帧缓冲大小 (字节) */
} mk_disp_info_t;

/* ================================================================
 * 显示设备与驱动操作接口
 * ================================================================ */

/* 前向声明 */
typedef struct mk_disp_dev  mk_disp_dev_t;
typedef struct mk_disp_ops  mk_disp_ops_t;

/**
 * @brief 显示驱动必须实现的硬件操作接口 (仅 3 个操作)
 */
struct mk_disp_ops
{
    /**
     * @brief 硬件初始化
     *
     * 配置通信接口 (SPI/GPIO)，发送初始化序列。
     *
     * @param dev 显示设备
     * @return 0 成功，负值失败
     */
    int  (*init)(mk_disp_dev_t *dev);

    /**
     * @brief 硬件去初始化
     */
    void (*deinit)(mk_disp_dev_t *dev);

    /**
     * @brief 将帧缓冲 (或指定区域) 刷新到显示硬件
     *
     * @param dev  显示设备
     * @param rect 脏矩形，NULL 表示全屏刷新
     * @return 0 成功，负值失败
     */
    int  (*flush)(mk_disp_dev_t *dev, const mk_disp_rect_t *rect);
};

/**
 * @brief 显示设备实例
 *
 * 每个物理显示器对应一个设备实例。
 * 内嵌 chardev 通过 devfs 暴露为 /dev/fbN 等设备节点。
 */
struct mk_disp_dev
{
    mk_slist_head_t        node;        /**< 全局设备链表节点 */
    const char         *name;        /**< 设备名称 ("fb0", "fb1", ...) */
    uint8_t            *fb;          /**< 帧缓冲指针 (由驱动分配) */
    mk_disp_info_t         info;        /**< 显示参数 */
    mk_spinlock_t          lock;        /**< 设备操作锁 */
    mk_ref_counter_t       ref;         /**< 引用计数 */
    uint32_t            write_pos;   /**< 帧缓冲写入位置 (字节偏移) */
    mk_disp_rect_t         dirty;       /**< 脏矩形 */
    bool_t              dirty_valid; /**< 是否有待刷新区域 */
    void               *driver_priv; /**< 驱动私有数据 */
    const mk_disp_ops_t   *ops;         /**< 硬件操作接口 */
    mk_chardev_t           dev;         /**< 嵌入式字符设备 */
};

/* ================================================================
 * 显示核心 API
 * ================================================================ */

/**
 * @brief 注册显示设备
 *
 * 验证参数，检查重名，初始化同步对象，注册内嵌 chardev，
 * 加入全局设备列表。重复 name 返回 -EEXIST。
 * 内部持有 disp_dev_list_lock mutex 保护链表并发访问。
 *
 * @param dev 显示设备指针
 * @return 0 成功，负值失败
 */
int mk_disp_dev_register(mk_disp_dev_t *dev);

/**
 * @brief 注销显示设备
 *
 * 从全局设备列表中移除设备并注销内嵌 chardev。
 * 调用者需确保引用计数为 0（所有 _put 已调用）。
 *
 * @param dev 显示设备指针
 * @return 0 成功，负值失败
 */
int mk_disp_dev_unregister(mk_disp_dev_t *dev);

/**
 * @brief 释放显示设备引用
 *
 * 对应 mk_disp_dev_find 获取的引用。
 * 每次 find 调用成功后必须配对调用 put。
 *
 * @param dev 显示设备指针（可为 NULL）
 */
void mk_disp_dev_put(mk_disp_dev_t *dev);

/**
 * @brief 按名称查找显示设备
 *
 * 内部持有 disp_dev_list_lock mutex 保护链表遍历，
 * 成功时递增引用计数。调用者使用完毕后必须调用 mk_disp_dev_put。
 *
 * @param name 设备名称 ("fb0", "fb1", ...)
 * @return 找到返回设备指针，否则 NULL
 */
mk_disp_dev_t *mk_disp_dev_find(const char *name);

/* ================================================================
 * 显示 ioctl 命令
 *
 * 编码空间规划:
 *   0x10-0x1F: 信息查询类
 *   0x20-0x2F: 刷新控制类
 *   0x30-0x3F: 显示操作类
 * ================================================================ */

/**
 * @brief 获取显示参数
 * @arg mk_disp_info_t* 输出: width/height/bpp/fb_size
 */
#define MK_DISP_IOC_GET_INFO   0x10

/**
 * @brief 设置帧缓冲写入位置
 * @arg const uint32_t* 字节偏移 (0 ~ fb_size-1)
 */
#define MK_DISP_IOC_SEEK       0x11

/**
 * @brief 增量刷新脏矩形到显示屏
 * @arg NULL
 */
#define MK_DISP_IOC_FLUSH      0x20

/**
 * @brief 强制全屏刷新 (忽略脏矩形)
 * @arg NULL
 */
#define MK_DISP_IOC_FLUSH_ALL  0x21

/**
 * @brief 清屏 (填充 0x00 并全屏刷新)
 * @arg NULL
 */
#define MK_DISP_IOC_CLEAR      0x30
