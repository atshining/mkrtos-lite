/**
 * @file rwlock.h
 * @author ATShining (1358745329@qq.com)
 * @brief 读写锁 — 写者优先，支持超时等待和跨进程命名共享
 * @version 0.1
 * @date 2026-06-26
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <types.h>
#include <kobject.h>
#include <slist.h>
#include <thread.h>

/**
 * @brief 读写锁结构体
 *
 * 写者优先读写锁，支持：
 * - 多读者并发持有（readers 计数）
 * - 写者独占（writing + writer 标识）
 * - 写者优先：写者等待时阻塞新读者，防止写者饥饿
 * - 超时等待（纳秒精度）
 * - 优先级排序的等待队列（读者/写者两个独立队列）
 * - 命名对象支持（跨进程共享）
 * - ISR 安全的解锁操作（释放锁并唤醒等待者）
 * - 状态查询（mk_rwlock_get_count）
 *
 * @note 不支持读者→写者升级（与 POSIX pthread_rwlock_t 语义一致）。
 *       持有读锁的线程尝试获取写锁将返回 -EDEADLK。
 *       同样，已持有写锁的线程不可重复获取写锁（不可重入）。
 *       trylock 变体可安全在 ISR 上下文中调用（永不阻塞）。
 */
typedef struct mk_rwlock
{
    mk_kobject_t kobj;            //!< 内核对象
    int readers;               //!< 当前读者数量 (0 = 无锁)
    bool_t writing;            //!< 写者是否活跃
    mk_thread_t *writer;          //!< 当前写者线程 (NULL = 无写者)
    mk_slist_head_t read_wait;    //!< 读者等待队列 (按优先级降序排列)
    mk_slist_head_t write_wait;   //!< 写者等待队列 (按优先级降序排列)
} mk_rwlock_t;

/**
 * @brief 初始化静态分配的读写锁
 */
void mk_rwlock_init(mk_rwlock_t *rw);

/**
 * @brief 动态创建读写锁
 *
 * @return 成功返回读写锁指针，失败返回 NULL
 */
mk_rwlock_t *mk_rwlock_create(void);

/**
 * @brief 创建/打开命名读写锁（跨进程共享）
 *
 * 若 @p name 已注册为 rwlock 类型，则返回已存在的 rwlock（引用计数+1），
 * 并通过 @p existed 告知调用者。
 *
 * @param name    名称（最多 31 字符），用作全局标识
 * @param existed 输出：TRUE=对象已存在（打开），FALSE=新创建
 * @return 成功返回读写锁指针，失败返回 NULL
 */
mk_rwlock_t *mk_rwlock_create_named(const char *name, bool_t *existed);

/**
 * @brief 获取读锁（永久等待）
 *
 * 若无写者持有且无写者等待，立即获取读锁并返回。
 * 否则加入读者等待队列阻塞。
 *
 * @param rw 读写锁
 * @return 0 成功，-EDEADLK 写者重复加读锁，-EIDRM 已销毁
 */
int mk_rwlock_read_lock(mk_rwlock_t *rw);

/**
 * @brief 获取读锁，带毫秒超时
 *
 * @param timeout_ms 超时时间 (毫秒)。0=不等待，MK_WAIT_FOREVER=永久等待
 * @return 0 成功，-EBUSY 零超时无法获取，-ETIMEDOUT 超时，
 *         -EDEADLK 死锁，-EIDRM 已销毁
 */
int mk_rwlock_read_lock_timeout(mk_rwlock_t *rw, umword_t timeout_ms);

/**
 * @brief 获取读锁，带纳秒超时
 *
 * @param timeout_ns 超时时间 (纳秒)。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-EBUSY 零超时无法获取，-ETIMEDOUT 超时，
 *         -EDEADLK 死锁，-EIDRM 已销毁
 */
int mk_rwlock_read_lock_timeout_ns(mk_rwlock_t *rw, uint64_t timeout_ns);

/**
 * @brief 尝试获取读锁（非阻塞）
 *
 * @return 0 成功，-EBUSY 锁不可用，-EDEADLK 死锁
 */
int mk_rwlock_read_trylock(mk_rwlock_t *rw);

/**
 * @brief 释放读锁
 *
 * 若 readers 降为 0 且有写者等待，唤醒最高优先级写者。
 *
 * @return 0 成功
 */
int mk_rwlock_read_unlock(mk_rwlock_t *rw);

/**
 * @brief 释放读锁（ISR 安全版本）
 *
 * 与 mk_rwlock_read_unlock 功能相同，但当需要上下文切换时使用
 * mk_thread_schedule_defer() 延迟调度。可安全地在 ISR 上下文中调用。
 * 当最后一个读者退出且存在等待的写者时，会唤醒最高优先级写者。
 *
 * @return 0 成功
 */
int mk_rwlock_read_unlock_from_isr(mk_rwlock_t *rw);

/**
 * @brief 获取写锁（永久等待）
 *
 * 若 readers==0 且 writing==false，立即获取写锁并返回。
 * 否则加入写者等待队列阻塞。
 *
 * @param rw 读写锁
 * @return 0 成功，-EDEADLK 重复加写锁，-EIDRM 已销毁
 */
int mk_rwlock_write_lock(mk_rwlock_t *rw);

/**
 * @brief 获取写锁，带毫秒超时
 *
 * @param timeout_ms 超时时间 (毫秒)。0=不等待，MK_WAIT_FOREVER=永久等待
 * @return 0 成功，-EBUSY 零超时无法获取，-ETIMEDOUT 超时，
 *         -EDEADLK 死锁，-EIDRM 已销毁
 */
int mk_rwlock_write_lock_timeout(mk_rwlock_t *rw, umword_t timeout_ms);

/**
 * @brief 获取写锁，带纳秒超时
 *
 * @param timeout_ns 超时时间 (纳秒)。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-EBUSY 零超时无法获取，-ETIMEDOUT 超时，
 *         -EDEADLK 死锁，-EIDRM 已销毁
 */
int mk_rwlock_write_lock_timeout_ns(mk_rwlock_t *rw, uint64_t timeout_ns);

/**
 * @brief 尝试获取写锁（非阻塞）
 *
 * @return 0 成功，-EBUSY 锁不可用，-EDEADLK 死锁
 */
int mk_rwlock_write_trylock(mk_rwlock_t *rw);

/**
 * @brief 释放写锁
 *
 * 写者优先：若有写者等待唤醒一个写者；
 * 否则若有读者等待唤醒所有读者。
 *
 * @return 0 成功
 */
int mk_rwlock_write_unlock(mk_rwlock_t *rw);

/**
 * @brief 释放写锁（ISR 安全版本）
 *
 * 与 mk_rwlock_write_unlock 功能相同，但当需要上下文切换时使用
 * mk_thread_schedule_defer() 延迟调度。可安全地在 ISR 上下文中调用。
 *
 * 写者优先策略：
 * 1. 若有写者等待 → 唤醒最高优先级写者
 * 2. 否则若有读者等待 → 唤醒所有读者
 *
 * @return 0 成功
 */
int mk_rwlock_write_unlock_from_isr(mk_rwlock_t *rw);

/**
 * @brief 销毁动态创建的读写锁
 *
 * 唤醒所有等待者（它们将收到 -EIDRM），并调用 mk_kobject_list_remove
 * 启动引用计数递减，计数归零时释放内存。
 */
void mk_rwlock_destroy(mk_rwlock_t *rw);

/**
 * @brief 查询读写锁当前状态
 *
 * 在 cpulock 保护下原子性地读取内部状态。任一输出参数可为 NULL
 * 以跳过对应字段的查询。
 *
 * @param rw      读写锁
 * @param readers 输出：当前读者数量 (NULL=跳过)
 * @param writing 输出：写者是否活跃 (NULL=跳过)
 * @param writer  输出：当前写者线程 (NULL=跳过)
 * @return 0 成功
 */
int mk_rwlock_get_count(mk_rwlock_t *rw, int *readers, bool_t *writing,
                      mk_thread_t **writer);
