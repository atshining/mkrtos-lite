/**
 * @file poll.h
 * @brief POSIX poll() — I/O 多路复用
 *
 * 提供 struct pollfd、事件标志和 poll() 函数，
 * API 与 POSIX.1-2001 标准保持一致。
 */

#pragma once

#include <syscall.h>
#include <errno.h>

/* ================================================================
 * 类型定义
 * ================================================================ */

typedef unsigned int nfds_t;

struct pollfd
{
    int   fd;         /* 文件描述符 */
    short events;     /* 请求的事件（输入） */
    short revents;    /* 返回的事件（输出） */
};

/* ================================================================
 * 事件标志 — 必须与内核 poll.h 保持一致
 * ================================================================ */

#define POLLIN      0x001   /* 可非阻塞读 */
#define POLLPRI     0x002   /* 高优先级数据可读（保留） */
#define POLLOUT     0x004   /* 可非阻塞写 */
#define POLLERR     0x008   /* 错误条件（仅输出） */
#define POLLHUP     0x010   /* 设备挂起（仅输出） */
#define POLLNVAL    0x020   /* fd 无效（仅输出） */

/* ================================================================
 * poll() — 等待多个文件描述符就绪
 *
 * @param fds         pollfd 数组
 * @param nfds        数组元素个数
 * @param timeout_ms  超时毫秒: -1=永久, 0=非阻塞, >0=超时
 * @return >=0        就绪 fd 数量
 * @return -1         错误，errno 设置
 * ================================================================ */

static inline int poll(struct pollfd *fds, nfds_t nfds, int timeout_ms)
{
    long r = __syscall(SYS_poll, (long)fds, (long)nfds, (long)timeout_ms);
    if (r < 0)
    {
        errno = (int)(-r);
        return -1;
    }
    return (int)r;
}
