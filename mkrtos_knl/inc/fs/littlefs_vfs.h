/**
 * @file littlefs_vfs.h
 * @author ATShining (1358745329@qq.com)
 * @brief LittleFS VFS 适配层 — 将 littlefs 注册为 VFS 文件系统
 * @version 0.2
 * @date 2026-06-15
 *
 * @copyright Copyright (c) 2026
 *
 * 支持可插拔块设备后端，默认使用 RAM 块设备。
 * 文件系统可自动挂载到 /data，也可手动通过 mount_with_config 挂载。
 */
#pragma once

#include <vfs.h>
#include <lfs.h>

/**
 * @brief 初始化并注册 littlefs 文件系统类型
 *
 * 不创建挂载点——挂载由 fs_init.c 在引导阶段完成。
 *
 * @return int 0 成功，负值失败
 */
int littlefs_init(void);

/**
 * @brief 使用预配置的 lfs_config 挂载 littlefs（可插拔后端入口）
 *
 * 调用者负责配置 lfs_config（块设备回调、缓冲区等）。
 * 此函数接管 config 中所有缓冲区的所有权，卸载时自动释放。
 *
 * 若设备未格式化，自动调用 lfs_format 后重试。
 *
 * @param path   挂载路径（如 "/data"）
 * @param cfg    预配置的 lfs_config（必须已填充块设备回调）
 * @param fs_data 由调用者分配的 littlefs_fs_data_t（可为 NULL，内部分配）
 * @return int 0 成功，负值失败
 */
int littlefs_mount_with_config(const char *path, struct lfs_config *cfg,
                               void *fs_data);

/**
 * @brief 卸载 littlefs 并释放所有资源
 *
 * 执行 lfs_unmount → lfs_rambd_destroy → 释放缓冲区和 fs_data。
 * 也会从 VFS 卸载。
 *
 * @param path 挂载路径
 * @return int 0 成功，负值失败
 */
int littlefs_destroy_mount(const char *path);

/**
 * @brief 创建 RAM 块设备并挂载 littlefs（便捷函数）
 *
 * 内部调用 littlefs_mount_with_config，使用 lfs_rambd 后端。
 *
 * @param path    挂载路径（如 "/data"）
 * @param blk_cnt 块设备块数，0 使用 Kconfig 默认值
 * @return int 0 成功，负值失败
 */
int littlefs_create_mount(const char *path, lfs_size_t blk_cnt);

/**
 * @brief 挂载 LittleFS 到指定块设备（通用入口）
 *
 * 调用者只需提供挂载路径和块设备名称（如 "flash0"），
 * 底层自动通过 blkdev_find() 解析设备并构建 lfs_config。
 * 若设备未格式化，自动执行 lfs_format 后重试挂载。
 *
 * 使用示例：
 *   littlefs_mount("/data", "flash0");
 *
 * @param mount_path   VFS 挂载路径（如 "/data"）
 * @param blkdev_name  块设备名称（如 "flash0"）
 * @return int 0 成功，负值失败
 */
int littlefs_mount(const char *mount_path, const char *blkdev_name);

/** 默认块数（Kconfig 未启用时的后备值） */
#ifndef LFS_VFS_DEFAULT_BLOCK_COUNT
#define LFS_VFS_DEFAULT_BLOCK_COUNT 128
#endif

/** 内部路径缓冲区大小（从 Kconfig 获取或使用默认值） */
#ifndef CONFIG_VFS_LITTLEFS_PATH_MAX
#define LFS_VFS_PATH_MAX 64
#else
#define LFS_VFS_PATH_MAX CONFIG_VFS_LITTLEFS_PATH_MAX
#endif
