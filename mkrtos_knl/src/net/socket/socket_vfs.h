/**
 * @file socket_vfs.h
 * @brief Socket VFS 集成 — 将 socket fd 注册到 VFS fd 表
 *
 * 每个 socket 是一个 mk_vfs_file_t，挂载在共享的 socketfs node 下。
 * node->ops->poll 实现 poll/select 支持，
 * node->ops->close 实现 netconn 清理。
 */

#pragma once

#include <vfs.h>

struct netconn;

/** 初始化 socket 文件系统 (网络启动时调用一次) */
int mk_socket_vfs_init(void);

/** 创建 socket fd (替代 mk_socket_alloc) */
int  mk_socket_fd_create(struct netconn *conn, int domain, int type, int protocol);

/** 从 fd 获取 netconn */
struct netconn *mk_socket_fd_to_netconn(int fd);

/** 通知所有 socket poll 等待者 (tcpip 线程收到数据时调用) */
void mk_socket_vfs_poll_notify(void);
