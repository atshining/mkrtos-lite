/**
 * @file select.h
 * @brief POSIX select() — 基于 poll() 实现
 *
 * 用户态 select() 将 fd_set 转换为 pollfd[]，调用 poll() syscall。
 */

#pragma once

#include <syscall.h>
#include <errno.h>

/* ---- timeval (代替 sys/time.h) ---- */
struct timeval {
    long tv_sec;
    long tv_usec;
};

/* ---- fd_set ---- */
#define FD_SETSIZE  64

typedef struct {
    unsigned int fds_bits[FD_SETSIZE / (8 * sizeof(unsigned int))];
} fd_set;

static inline void FD_ZERO(fd_set *set)
{
    for (unsigned int i = 0; i < sizeof(set->fds_bits) / sizeof(set->fds_bits[0]); i++) {
        set->fds_bits[i] = 0;
    }
}

static inline void FD_SET(int fd, fd_set *set)
{
    if (fd >= 0 && fd < FD_SETSIZE) {
        set->fds_bits[(unsigned int)fd / 32] |= (1u << ((unsigned int)fd % 32));
    }
}

static inline void FD_CLR(int fd, fd_set *set)
{
    if (fd >= 0 && fd < FD_SETSIZE) {
        set->fds_bits[(unsigned int)fd / 32] &= ~(1u << ((unsigned int)fd % 32));
    }
}

static inline int FD_ISSET(int fd, fd_set *set)
{
    if (fd >= 0 && fd < FD_SETSIZE) {
        return (set->fds_bits[(unsigned int)fd / 32] & (1u << ((unsigned int)fd % 32))) != 0;
    }
    return 0;
}

/**
 * @brief select() — 转为 poll() 调用
 *
 * 将 fd_set 展开为 pollfd[] 数组，然后调用 poll() syscall。
 * 支持混用 VFS fd 和 socket fd (TD#3)。
 */
static inline int select(int nfds, fd_set *readfds, fd_set *writefds,
                          fd_set *exceptfds, struct timeval *timeout)
{
    /* 简化实现：仅支持最多 FD_SETSIZE 个 fd
     * 完整实现需要动态分配 pollfd[] 或使用内核中的转换。
     * 当前委托给内核 sys_select (93)，由内核完成转换。 */
    long r = __syscall4(SYSCALL_SELECT, (long)nfds,
                        (long)readfds, (long)writefds,
                        (long)(timeout ? ((timeout->tv_sec * 1000) + (timeout->tv_usec / 1000)) : -1));
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}
