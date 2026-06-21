/**
 * @file unistd.h
 * @brief POSIX 风格的系统调用封装 — 用户态应用唯一需要包含的头文件
 *
 * 提供 open/close/read/write/lseek/ioctl/stat/fstat/mkdir/rmdir/unlink/rename
 * 等标准文件操作接口。每个函数将内核返回的负错误码转换为 errno + -1 的 POSIX 约定。
 */

#pragma once

#include <syscall.h>
#include <errno.h>
#include <stddef.h>

/* ================================================================
 * 基本类型 — 与内核 types.h 兼容
 * ================================================================ */

typedef long off_t;

/* ================================================================
 * struct stat — 必须与内核 vfs.h 中 struct stat 二进制兼容
 *
 * 布局:
 *   offset 0:  st_dev     (4 bytes)
 *   offset 4:  st_ino     (4 bytes)
 *   offset 8:  st_mode    (2 bytes)
 *   offset 10: st_nlink   (2 bytes)
 *   offset 12: st_size    (4 bytes)
 *   offset 16: st_blksize (4 bytes)
 *   offset 20: st_blocks  (4 bytes)
 *   total: 24 bytes
 * ================================================================ */

struct stat {
    unsigned int   st_dev;     /* 设备 ID */
    unsigned int   st_ino;     /* inode 号 */
    unsigned short st_mode;    /* 文件类型与权限 */
    unsigned short st_nlink;   /* 硬链接数 */
    unsigned int   st_size;    /* 文件大小 */
    unsigned int   st_blksize; /* 块大小 */
    unsigned int   st_blocks;  /* 块数量 */
};

/* ================================================================
 * 文件打开标志 — 必须与内核 fcntl.h 一致
 * ================================================================ */

#define O_RDONLY    00000000    /* 只读 */
#define O_WRONLY    00000001    /* 只写 */
#define O_RDWR      00000002    /* 读写 */
#define O_ACCMODE   00000003    /* 访问模式掩码 */
#define O_CREAT     00000100    /* 文件不存在时创建 */
#define O_EXCL      00000200    /* 与 O_CREAT 一起使用 */
#define O_TRUNC     00001000    /* 截断 */
#define O_APPEND    00002000    /* 追加 */
#define O_NONBLOCK    04000     /* 非阻塞 */

/* ================================================================
 * lseek whence 值 — 必须与内核一致
 * ================================================================ */

#define SEEK_SET    0
#define SEEK_CUR    1
#define SEEK_END    2

/* ================================================================
 * stat 文件类型掩码 — 必须与内核 vfs.h 一致
 * ================================================================ */

#define S_IFMT   0170000
#define S_IFDIR  0040000
#define S_IFCHR  0020000
#define S_IFREG  0100000
#define S_IFBLK  0060000

/* ================================================================
 * POSIX 文件操作系统调用封装
 *
 * 约定: 内核返回负数表示错误，封装函数将其转换为:
 *   errno = -ret, 返回 -1
 * ================================================================ */

static inline int open(const char *path, int flags)
{
    long r = __syscall(SYS_open, (long)path, flags, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int close(int fd)
{
    long r = __syscall(SYS_close, fd, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int read(int fd, void *buf, size_t len)
{
    long r = __syscall(SYS_read, fd, (long)buf, (long)len);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int write(int fd, const void *buf, size_t len)
{
    long r = __syscall(SYS_write, fd, (long)buf, (long)len);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline off_t lseek(int fd, off_t offset, int whence)
{
    long r = __syscall(SYS_lseek, fd, offset, whence);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (off_t)r;
}

static inline int ioctl(int fd, int cmd, void *arg)
{
    long r = __syscall(SYS_ioctl, fd, cmd, (long)arg);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int stat(const char *path, struct stat *buf)
{
    long r = __syscall(SYS_stat, (long)path, (long)buf, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int fstat(int fd, struct stat *buf)
{
    long r = __syscall(SYS_fstat, fd, (long)buf, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int mkdir(const char *path)
{
    long r = __syscall(SYS_mkdir, (long)path, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int rmdir(const char *path)
{
    long r = __syscall(SYS_rmdir, (long)path, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int unlink(const char *path)
{
    long r = __syscall(SYS_unlink, (long)path, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int rename(const char *oldpath, const char *newpath)
{
    long r = __syscall(SYS_rename, (long)oldpath, (long)newpath, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 挂起当前线程指定毫秒数
 *
 * 让出 CPU，使 idle 线程有机会回收僵尸资源。
 * 基于 schedule_timeout，1 tick = 1ms。
 *
 * @param ms 挂起毫秒数，0 = 仅 yield
 */
static inline void sleep_ms(unsigned int ms)
{
    __syscall(SYS_sleep_ms, (long)ms, 0, 0);
}
