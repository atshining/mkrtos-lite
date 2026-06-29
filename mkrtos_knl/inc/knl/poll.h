/**
 * @file poll.h
 * @author ATShining (1358745329@qq.com)
 * @brief poll 多路 I/O 复用 — 内核侧类型定义
 * @version 0.1
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2026
 *
 * 提供 struct pollfd、事件标志和 mk_poll_waiter_t，
 * 由 VFS 和用户态 poll.h 共享事件标志值。
 */
#pragma once

#include <types.h>
#include <slist.h>

/* ================================================================
 * 事件标志 — 与 POSIX 标准保持一致
 * ================================================================ */

#define POLLIN      0x001   /* 可非阻塞读 */
#define POLLPRI     0x002   /* 高优先级数据可读（保留） */
#define POLLOUT     0x004   /* 可非阻塞写 */
#define POLLERR     0x008   /* 错误条件（仅输出） */
#define POLLHUP     0x010   /* 设备挂起（仅输出） */
#define POLLNVAL    0x020   /* fd 无效（仅输出） */

/* ================================================================
 * pollfd 结构体 — 必须与用户态布局一致
 * ================================================================ */

struct pollfd
{
    int   fd;         /* 文件描述符 */
    short events;     /* 请求的事件（输入） */
    short revents;    /* 返回的事件（输出） */
};

typedef unsigned int nfds_t;

/* ================================================================
 * mk_poll_waiter_t — 每个被等待的 fd 一个实例（栈上分配）
 *
 * 挂入 mk_chardev_t.poll_waiters 链表。
 * 当 ISR 有数据到达时，mk_chardev_poll_notify() 遍历此链表
 * 并调用 mk_thread_signal_wakeup() 唤醒等待线程。
 * ================================================================ */

typedef struct mk_poll_waiter
{
    mk_slist_head_t node;       /* 链入 mk_chardev_t.poll_waiters */
    struct mk_thread *thread;   /* 被唤醒的线程 */
} mk_poll_waiter_t;
