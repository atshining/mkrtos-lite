/**
 * @file appfs_vfs.h
 * @author ATShining (1358745329@qq.com)
 * @brief appfs VFS 适配层 — 将 appfs 挂载为 VFS 文件系统
 * @version 0.1
 * @date 2026-06-18
 *
 * @copyright Copyright (c) 2026
 *
 * 设计要点：
 * - 通过 blkdev ioctl 获取 flash 内存映射基地址，零 RAM 缓存
 * - 扁平命名空间，无子目录（mkdir/rmdir 返回 -ENOTSUP）
 * - 支持 MK_APPFS_IOC_GET_FILE_ADDR 获取文件 flash 地址（用于 XIP）
 */
#pragma once

#include <vfs.h>

/** @brief 注册 appfs 文件系统类型到 VFS */
int mk_appfs_vfs_init(void);

/* ================================================================
 * appfs 自定义 IOCTL 命令
 * ================================================================ */

/** @brief 获取文件在 flash 中的绝对地址（用于 XIP 就地执行） */
#define MK_APPFS_IOC_GET_FILE_ADDR   0x1001

/** @brief 整理文件系统碎片（调用 appfs_arrange_files） */
#define MK_APPFS_IOC_ARRANGE_FILES   0x1002

/** @brief 文件 flash 地址信息 */
typedef struct mk_appfs_file_addr {
    unsigned long addr;   /**< 文件数据在 flash 中的绝对地址 */
    size_t size;          /**< 文件大小 */
} mk_appfs_file_addr_t;
