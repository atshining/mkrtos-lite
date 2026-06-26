/**
 * @file sync.h
 * @brief 同步对象系统调用封装 — mutex 和 semaphore
 *
 * 提供用户态可用的互斥锁和信号量接口。
 * 每个函数将内核返回的负错误码转换为 errno + -1 的 POSIX 约定。
 * handle 为任务内唯一标识符，仅对创建任务有效。
 */

#pragma once

#include <syscall.h>
#include <errno.h>
#include <stdint.h>

/**
 * @brief 超时永久等待哨兵值
 *
 * 超时参数语义：0 = 不等待（立即返回），WAIT_FOREVER = 永久等待。
 * 用于 unsigned long 类型的 ms 超时参数。
 */
#define WAIT_FOREVER    ((unsigned long)0xFFFFFFFF)

/**
 * @brief 超时永久等待哨兵值（纳秒版本）
 *
 * 用于 unsigned long long 类型的纳秒超时参数。
 */
#define WAIT_FOREVER_NS ((unsigned long long)0xFFFFFFFFFFFFFFFF)

/* ================================================================
 * Mutex 操作
 * ================================================================ */

/**
 * @brief 创建互斥锁
 * @return >=0 handle，失败返回 -1 并设置 errno
 */
static inline int mutex_create(void)
{
    long r = __syscall(SYS_mutex_create, 0, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 锁定互斥锁
 * @param handle     互斥锁句柄
 * @param timeout_ms 超时毫秒数。0=不等待，WAIT_FOREVER=永久等待
 * @return 0 成功，-1 失败 (errno: EDEADLK 死锁, ETIMEDOUT 超时)
 *
 * @note 内部将 ms 转换为 ns 后调用 SYS_mutex_lock_ns，
 *       避免用户态 ms → 内核 ms → 内核 ns 的双重转换。
 */
static inline int mutex_lock(int handle, unsigned long timeout_ms)
{
    unsigned long long timeout_ns;
    if (timeout_ms == WAIT_FOREVER)
        timeout_ns = WAIT_FOREVER_NS;
    else
        timeout_ns = (unsigned long long)timeout_ms * 1000000ULL;

    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall(SYS_mutex_lock_ns, handle, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 尝试锁定互斥锁 (非阻塞)
 * @param handle 互斥锁句柄
 * @return 0 成功，-1 失败 (errno=EBUSY 表示已被持有)
 */
static inline int mutex_trylock(int handle)
{
    long r = __syscall(SYS_mutex_trylock, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 解锁互斥锁
 * @param handle 互斥锁句柄
 * @return 0 成功，-1 失败 (errno=EPERM 表示不是持有者)
 */
static inline int mutex_unlock(int handle)
{
    long r = __syscall(SYS_mutex_unlock, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 带纳秒超时的锁定互斥锁
 * @param handle     互斥锁句柄
 * @param timeout_ns 超时纳秒数。0=不等待，WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-1 失败 (errno: EDEADLK, ETIMEDOUT)
 */
static inline int mutex_lock_ns(int handle, unsigned long long timeout_ns)
{
    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall(SYS_mutex_lock_ns, handle, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 销毁互斥锁
 * @param handle 互斥锁句柄
 * @return 0 成功，-1 失败
 */
static inline int mutex_destroy(int handle)
{
    long r = __syscall(SYS_mutex_destroy, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/* ================================================================
 * Semaphore 操作
 * ================================================================ */

/**
 * @brief 创建信号量
 * @param initial_count 初始计数值
 * @param max_count     最大计数值
 * @return >=0 handle，失败返回 -1 并设置 errno
 */
static inline int sem_create(int initial_count, int max_count)
{
    long r = __syscall(SYS_sem_create, initial_count, max_count, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 等待信号量 (P 操作)
 * @param handle     信号量句柄
 * @param timeout_ms 超时毫秒数。0=不等待，WAIT_FOREVER=永久等待
 * @return 0 成功，-1 失败 (errno: ETIMEDOUT 超时)
 *
 * @note 内部将 ms 转换为 ns 后调用 SYS_sem_wait_ns，
 *       避免用户态 ms → 内核 ms → 内核 ns 的双重转换。
 */
static inline int sem_wait(int handle, unsigned long timeout_ms)
{
    unsigned long long timeout_ns;
    if (timeout_ms == WAIT_FOREVER)
        timeout_ns = WAIT_FOREVER_NS;
    else
        timeout_ns = (unsigned long long)timeout_ms * 1000000ULL;

    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall(SYS_sem_wait_ns, handle, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 等待信号量 (P 操作)，带纳秒超时
 * @param handle     信号量句柄
 * @param timeout_ns 超时纳秒数。0=不等待，WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-1 失败 (errno: ETIMEDOUT 超时)
 */
static inline int sem_wait_ns(int handle, unsigned long long timeout_ns)
{
    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall(SYS_sem_wait_ns, handle, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 尝试等待信号量 (非阻塞 P 操作)
 * @param handle 信号量句柄
 * @return 0 成功，-1 失败 (errno=EAGAIN 表示计数不足)
 */
static inline int sem_trywait(int handle)
{
    long r = __syscall(SYS_sem_trywait, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 释放信号量 (V 操作)
 * @param handle 信号量句柄
 * @return 0 成功，-1 失败 (errno=EOVERFLOW 表示已达最大计数)
 */
static inline int sem_post(int handle)
{
    long r = __syscall(SYS_sem_post, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 销毁信号量
 * @param handle 信号量句柄
 * @return 0 成功，-1 失败
 */
static inline int sem_destroy(int handle)
{
    long r = __syscall(SYS_sem_destroy, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 查询信号量当前计数值
 * @param handle 信号量句柄
 * @return >=0 当前计数值，-1 失败
 */
static inline int sem_get_count(int handle)
{
    long r = __syscall(SYS_sem_get_count, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/* ================================================================
 * 命名同步对象操作（跨进程共享）
 * ================================================================ */

/**
 * @brief 创建/打开命名互斥锁（跨进程共享）
 * @param name 名称（最多 31 字符）
 * @return >=0 handle，-1 失败 (errno: ENOMEM)
 */
static inline int mutex_create_named(const char *name)
{
    long r = __syscall4(SYS_sync_create_named, 0, (long)name, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 打开已存在的命名互斥锁
 * @param name 名称
 * @return >=0 handle，-1 失败 (errno: ENOENT)
 */
static inline int mutex_open_named(const char *name)
{
    long r = __syscall(SYS_sync_open_named, 0, (long)name, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 创建/打开命名信号量（跨进程共享）
 * @param name           名称（最多 31 字符）
 * @param initial_count  初始计数值
 * @param max_count      最大计数值
 * @return >=0 handle，-1 失败 (errno: ENOMEM)
 */
static inline int sem_create_named(const char *name, int initial_count, int max_count)
{
    long r = __syscall4(SYS_sync_create_named, 1, (long)name,
                        initial_count, max_count);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 打开已存在的命名信号量
 * @param name 名称
 * @return >=0 handle，-1 失败 (errno: ENOENT)
 */
static inline int sem_open_named(const char *name)
{
    long r = __syscall(SYS_sync_open_named, 1, (long)name, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 创建/打开命名消息队列（跨进程共享）
 * @param name     名称（最多 31 字符）
 * @param max_msgs 最大消息数
 * @param msg_size 每条消息的固定字节数（必须 > 0）
 * @return >=0 handle，-1 失败 (errno: ENOMEM)
 */
static inline int mq_create_named(const char *name, size_t max_msgs, size_t msg_size)
{
    long r = __syscall4(SYS_sync_create_named, 2, (long)name,
                        (long)max_msgs, (long)msg_size);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 打开已存在的命名消息队列
 * @param name 名称
 * @return >=0 handle，-1 失败 (errno: ENOENT)
 */
static inline int mq_open_named(const char *name)
{
    long r = __syscall(SYS_sync_open_named, 2, (long)name, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 释放同步对象 handle（优雅释放，不销毁底层对象）
 *
 * 仅释放本进程对同步对象的引用。底层对象在所有引用者释放后才自动销毁。
 * 可用于命名和匿名对象。对于命名对象，推荐使用此函数而非 destroy。
 *
 * @param handle 同步对象句柄
 * @return 0 成功，-1 失败 (errno: EINVAL)
 */
static inline int sync_close(int handle)
{
    long r = __syscall(SYS_sync_close, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 查询同步对象引用计数
 * @param handle 同步对象句柄
 * @return >=0 引用计数，-1 失败
 */
static inline int sync_get_refcount(int handle)
{
    long r = __syscall(SYS_sync_get_refcount, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/* ================================================================
 * 消息队列用户态操作
 * ================================================================ */

/**
 * @brief 发送消息到消息队列
 * @param handle     消息队列句柄
 * @param data       数据缓冲区（至少 msg_size 字节）
 * @param timeout_ms 超时毫秒数。0=不等待，WAIT_FOREVER=永久等待
 * @return 0 成功，-1 失败 (errno: ETIMEDOUT, EIDRM)
 */
static inline int mq_send(int handle, const void *data, unsigned long timeout_ms)
{
    unsigned long long timeout_ns;
    if (timeout_ms == WAIT_FOREVER)
        timeout_ns = WAIT_FOREVER_NS;
    else
        timeout_ns = (unsigned long long)timeout_ms * 1000000ULL;

    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall4(SYS_mq_send, handle, (long)data, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 尝试发送消息（非阻塞）
 * @param handle 消息队列句柄
 * @param data   数据缓冲区
 * @return 0 成功，-1 失败 (errno: EAGAIN)
 */
static inline int mq_try_send(int handle, const void *data)
{
    int r = mq_send(handle, data, 0);
    /* mq_send 超时=0 时返回 ETIMEDOUT，转为 POSIX EAGAIN */
    if (r < 0 && errno == ETIMEDOUT)
        errno = EAGAIN;
    return r;
}

/**
 * @brief 从消息队列接收消息
 * @param handle     消息队列句柄
 * @param buf        接收缓冲区（至少 msg_size 字节）
 * @param timeout_ms 超时毫秒数。0=不等待，WAIT_FOREVER=永久等待
 * @return >0 读取字节数，-1 失败 (errno: ETIMEDOUT, EIDRM)
 */
static inline int mq_recv(int handle, void *buf, unsigned long timeout_ms)
{
    unsigned long long timeout_ns;
    if (timeout_ms == WAIT_FOREVER)
        timeout_ns = WAIT_FOREVER_NS;
    else
        timeout_ns = (unsigned long long)timeout_ms * 1000000ULL;

    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall4(SYS_mq_recv, handle, (long)buf, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 尝试接收消息（非阻塞）
 * @param handle 消息队列句柄
 * @param buf    接收缓冲区
 * @return >0 读取字节数，-1 失败 (errno: EAGAIN)
 */
static inline int mq_try_recv(int handle, void *buf)
{
    int r = mq_recv(handle, buf, 0);
    /* mq_recv 超时=0 时返回 ETIMEDOUT，转为 POSIX EAGAIN */
    if (r < 0 && errno == ETIMEDOUT)
        errno = EAGAIN;
    return r;
}

/**
 * @brief 查询消息队列当前消息数
 * @param handle 消息队列句柄
 * @return >=0 消息数，-1 失败
 */
static inline int mq_get_count(int handle)
{
    long r = __syscall(SYS_mq_get_count, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/* ================================================================
 * 条件变量 (Condvar) 操作
 *
 * 与 mutex 配合使用。condvar_wait 原子性地释放 mutex 并阻塞，
 * 被唤醒后重新获取 mutex 再返回。
 * ================================================================ */

/**
 * @brief 创建条件变量
 * @return >=0 handle，失败返回 -1 并设置 errno
 */
static inline int condvar_create(void)
{
    long r = __syscall(SYS_condvar_create, 0, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 创建/打开命名条件变量（跨进程共享）
 * @param name 名称（最多 31 字符）
 * @return >=0 handle，-1 失败 (errno: ENOMEM)
 */
static inline int condvar_create_named(const char *name)
{
    long r = __syscall4(SYS_sync_create_named, 3, (long)name, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 打开已存在的命名条件变量
 * @param name 名称
 * @return >=0 handle，-1 失败 (errno: ENOENT)
 */
static inline int condvar_open_named(const char *name)
{
    long r = __syscall(SYS_sync_open_named, 3, (long)name, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 等待条件变量（带毫秒超时）
 *
 * 调用者必须先持有 mtx_handle。此函数原子性地：
 * 1. 释放 mtx_handle
 * 2. 阻塞等待直到被 signal/broadcast 唤醒或超时
 * 3. 重新获取 mtx_handle
 *
 * @param cv_handle   条件变量句柄
 * @param mtx_handle  互斥锁句柄（当前线程必须已持有）
 * @param timeout_ms  超时毫秒数。0=不等待，WAIT_FOREVER=永久等待
 * @return 0 成功，-1 失败 (errno: ETIMEDOUT, EPERM, EIDRM)
 */
static inline int condvar_wait(int cv_handle, int mtx_handle,
                               unsigned long timeout_ms)
{
    unsigned long long timeout_ns;
    if (timeout_ms == WAIT_FOREVER)
        timeout_ns = WAIT_FOREVER_NS;
    else
        timeout_ns = (unsigned long long)timeout_ms * 1000000ULL;

    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall4(SYS_condvar_wait, cv_handle, mtx_handle, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 等待条件变量（带纳秒超时）
 *
 * @param cv_handle   条件变量句柄
 * @param mtx_handle  互斥锁句柄
 * @param timeout_ns  超时纳秒数。0=不等待，WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-1 失败
 */
static inline int condvar_wait_ns(int cv_handle, int mtx_handle,
                                   unsigned long long timeout_ns)
{
    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall4(SYS_condvar_wait, cv_handle, mtx_handle, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 唤醒一个等待者（signal）
 * @param cv_handle 条件变量句柄
 * @return 0 成功，-1 失败
 */
static inline int condvar_signal(int cv_handle)
{
    long r = __syscall(SYS_condvar_signal, cv_handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 唤醒所有等待者（broadcast）
 * @param cv_handle 条件变量句柄
 * @return 0 成功，-1 失败
 */
static inline int condvar_broadcast(int cv_handle)
{
    long r = __syscall(SYS_condvar_broadcast, cv_handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 销毁条件变量
 * @param cv_handle 条件变量句柄
 * @return 0 成功，-1 失败
 */
static inline int condvar_destroy(int cv_handle)
{
    long r = __syscall(SYS_condvar_destroy, cv_handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/* ================================================================
 * 读写锁 (RWLock) 操作
 *
 * 写者优先读写锁，支持：
 * - 多读者并发持有
 * - 写者独占访问
 * - 超时等待（毫秒/纳秒精度）
 * - 命名对象（跨进程共享）
 * ================================================================ */

/**
 * @brief 创建读写锁
 * @return >=0 handle，失败返回 -1 并设置 errno
 */
static inline int rwlock_create(void)
{
    long r = __syscall(SYS_rwlock_create, 0, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 创建/打开命名读写锁（跨进程共享）
 * @param name 名称（最多 31 字符）
 * @return >=0 handle，-1 失败 (errno: ENOMEM)
 */
static inline int rwlock_create_named(const char *name)
{
    long r = __syscall4(SYS_sync_create_named, 4, (long)name, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 打开已存在的命名读写锁
 * @param name 名称
 * @return >=0 handle，-1 失败 (errno: ENOENT)
 */
static inline int rwlock_open_named(const char *name)
{
    long r = __syscall(SYS_sync_open_named, 4, (long)name, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 获取读锁（带毫秒超时）
 *
 * 若无写者持有且无写者等待，立即获取读锁并返回。
 * 否则阻塞等待直到可获取或超时。
 *
 * @param handle     读写锁句柄
 * @param timeout_ms 超时毫秒数。0=不等待，WAIT_FOREVER=永久等待
 * @return 0 成功，-1 失败 (errno: EBUSY, ETIMEDOUT, EDEADLK, EIDRM)
 */
static inline int rwlock_read_lock(int handle, unsigned long timeout_ms)
{
    unsigned long long timeout_ns;
    if (timeout_ms == WAIT_FOREVER)
        timeout_ns = WAIT_FOREVER_NS;
    else
        timeout_ns = (unsigned long long)timeout_ms * 1000000ULL;

    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall(SYS_rwlock_read_lock, handle, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 获取读锁（带纳秒超时）
 *
 * @param handle     读写锁句柄
 * @param timeout_ns 超时纳秒数。0=不等待，WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-1 失败
 */
static inline int rwlock_read_lock_ns(int handle, unsigned long long timeout_ns)
{
    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall(SYS_rwlock_read_lock, handle, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 尝试获取读锁（非阻塞）
 * @param handle 读写锁句柄
 * @return 0 成功，-1 失败 (errno=EBUSY 表示锁不可用)
 */
static inline int rwlock_read_trylock(int handle)
{
    return rwlock_read_lock_ns(handle, 0);
}

/**
 * @brief 释放读锁
 * @param handle 读写锁句柄
 * @return 0 成功，-1 失败
 */
static inline int rwlock_read_unlock(int handle)
{
    long r = __syscall(SYS_rwlock_read_unlock, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 获取写锁（带毫秒超时）
 *
 * 若 readers==0 且 writing==false，立即获取写锁并返回。
 * 否则阻塞等待直到可获取或超时。
 *
 * @param handle     读写锁句柄
 * @param timeout_ms 超时毫秒数。0=不等待，WAIT_FOREVER=永久等待
 * @return 0 成功，-1 失败 (errno: EBUSY, ETIMEDOUT, EDEADLK, EIDRM)
 */
static inline int rwlock_write_lock(int handle, unsigned long timeout_ms)
{
    unsigned long long timeout_ns;
    if (timeout_ms == WAIT_FOREVER)
        timeout_ns = WAIT_FOREVER_NS;
    else
        timeout_ns = (unsigned long long)timeout_ms * 1000000ULL;

    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall(SYS_rwlock_write_lock, handle, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 获取写锁（带纳秒超时）
 *
 * @param handle     读写锁句柄
 * @param timeout_ns 超时纳秒数。0=不等待，WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-1 失败
 */
static inline int rwlock_write_lock_ns(int handle, unsigned long long timeout_ns)
{
    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall(SYS_rwlock_write_lock, handle, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 尝试获取写锁（非阻塞）
 * @param handle 读写锁句柄
 * @return 0 成功，-1 失败 (errno=EBUSY 表示锁不可用)
 */
static inline int rwlock_write_trylock(int handle)
{
    return rwlock_write_lock_ns(handle, 0);
}

/**
 * @brief 释放写锁
 * @param handle 读写锁句柄
 * @return 0 成功，-1 失败
 */
static inline int rwlock_write_unlock(int handle)
{
    long r = __syscall(SYS_rwlock_write_unlock, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 销毁读写锁
 * @param handle 读写锁句柄
 * @return 0 成功，-1 失败
 */
static inline int rwlock_destroy(int handle)
{
    long r = __syscall(SYS_rwlock_destroy, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 查询读写锁当前状态
 *
 * 返回值编码：
 * - 低 16 位 (bits 0-15): 当前读者数量
 * - bit 16: 写者是否活跃 (1 = 有写者)
 *
 * @param handle 读写锁句柄
 * @return >=0 编码后的状态，-1 失败
 */
static inline int rwlock_get_count(int handle)
{
    long r = __syscall(SYS_rwlock_get_count, handle, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 查询读写锁当前读者数量
 * @return >=0 读者数，-1 失败
 */
static inline int rwlock_get_readers(int handle)
{
    int r = rwlock_get_count(handle);
    if (r < 0) return -1;
    return r & 0xFFFF;
}

/**
 * @brief 查询读写锁当前是否有写者
 * @return 1 有写者，0 无写者，-1 失败
 */
static inline int rwlock_is_writing(int handle)
{
    int r = rwlock_get_count(handle);
    if (r < 0) return -1;
    return (r >> 16) & 1;
}
