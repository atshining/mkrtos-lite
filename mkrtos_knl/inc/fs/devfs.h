/**
 * @file devfs.h
 * @author ATShining (1358745329@qq.com)
 * @brief devfs 设备文件系统 — 将 chardev 暴露为 /dev/ 下节点
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <vfs.h>

/**
 * @brief 初始化并注册 devfs 文件系统类型
 *
 * @return int 0 成功，负值失败
 */
int mk_devfs_init(void);
