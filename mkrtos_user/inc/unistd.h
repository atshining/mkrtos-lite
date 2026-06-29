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

/*
 * pthread_testcancel 前向声明 — 避免循环包含 pthread.h
 * usleep/sleep/nanosleep 是 POSIX 取消点, 被 cancel 唤醒时需调用
 */
extern void pthread_testcancel(void);

/* ================================================================
 * struct timespec — 用于 nanosleep
 * ================================================================ */

struct timespec {
    long tv_sec;   /* 秒 */
    long tv_nsec;  /* 纳秒 (0-999999999) */
};

/**
 * @brief POSIX 定时器规格 — 用于 timer_settime / timer_gettime
 */
struct itimerspec {
    struct timespec it_interval;  /**< 定时器周期 (0 = 单次) */
    struct timespec it_value;     /**< 首次到期时间 */
};

/** timer_settime flags: 使用绝对时间 */
#define TIMER_ABSTIME  1

/**
 * @brief 挂起当前线程指定纳秒数（底层系统调用封装）
 *
 * 64 位纳秒值通过两个 32 位参数传递给内核。
 * 基于高精度 schedule_timeout_ns，精度为纳秒级。
 *
 * @param ns 挂起纳秒数，0 = 仅 yield
 * @return >0 被提前唤醒（剩余纳秒），0 超时到期，<0 负 errno
 *
 * @note 返回值受限于 32 位 syscall 返回机制（r0），
 *       schedule_timeout_ns 的 64 位剩余纳秒值在返回用户态时
 *       被截断为 32 位。实际使用中 sleep/usleep/nanosleep
 *       均以有限超时调用，提前唤醒场景（无 POSIX 信号）极少触发。
 */
static inline long sleep_ns(unsigned long long ns)
{
    long _lo = (long)(ns & 0xFFFFFFFFULL);
    long _hi = (long)((ns >> 32) & 0xFFFFFFFFULL);
    return __syscall(SYS_sleep_ns, _lo, _hi, 0);
}

/**
 * @brief 挂起当前线程指定微秒数
 *
 * POSIX 取消点：若线程在 sleep 中被 pthread_cancel 唤醒，
 * 自动调用 pthread_testcancel() 执行取消流程。
 *
 * @param us 挂起微秒数，0 = 仅 yield
 * @return 0 成功
 */
static inline int usleep(unsigned int us)
{
    long r = sleep_ns((unsigned long long)us * 1000ULL);
    if (r == -ECANCELED)
        pthread_testcancel();
    return 0;
}

/**
 * @brief 挂起当前线程指定秒数
 *
 * POSIX 取消点：若线程在 sleep 中被 pthread_cancel 唤醒，
 * 自动调用 pthread_testcancel() 执行取消流程。
 *
 * @param s 挂起秒数，0 = 仅 yield
 * @return 0 成功
 */
static inline unsigned int sleep(unsigned int s)
{
    long r = sleep_ns((unsigned long long)s * 1000000000ULL);
    if (r == -ECANCELED)
        pthread_testcancel();
    return 0;
}

/**
 * @brief 高精度休眠（POSIX nanosleep）
 *
 * @param req  请求的休眠时间
 * @param rem  若被信号中断，剩余时间写入此处（可为 NULL）
 * @return 0 成功，-1 失败并设置 errno
 *
 * @note 当前 RTOS 无信号机制，sleep 不会被中断，
 *       rem 参数保留仅为 POSIX 兼容，不会被写入。
 */
static inline int nanosleep(const struct timespec *req, struct timespec *rem)
{
    unsigned long long ns;
    long r;

    if (!req || req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= 1000000000L)
    {
        errno = EINVAL;
        return -1;
    }

    ns = (unsigned long long)req->tv_sec * 1000000000ULL
       + (unsigned long long)req->tv_nsec;

    r = sleep_ns(ns);
    if (r == -ECANCELED)
        pthread_testcancel();

    (void)rem; /* 无信号中断，rem 不会被写入 */
    return 0;
}

/* ================================================================
 * 内核日志系统调用
 * ================================================================ */

/**
 * @brief 向内核日志系统写入一条日志
 *
 * @param level  日志级别 (1=ERROR, 2=WARNING, 3=INFO, 4=DEBUG, 5=VERBOSE)
 * @param tag    标签字符串（如 "APP_MQTT", "APP_UI"），最长 16 字符，可为 NULL
 * @param msg    日志消息（以 '\0' 结尾的字符串）
 * @return 0 成功，-1 失败并设置 errno
 */
static inline int klog_write(int level, const char *tag, const char *msg)
{
    long r = __syscall(SYS_klog_write, level, (long)tag, (long)msg);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}
