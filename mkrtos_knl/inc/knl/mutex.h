/**
 * @file mutex.h
 * @author ATShining (1358745329@qq.com)
 * @brief 互斥锁 — 支持超时和优先级继承
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <types.h>
#include <kobject.h>
#include <slist.h>
#include <thread.h>

/**
 * @brief 互斥锁结构体
 *
 * 非递归互斥锁，支持：
 * - 优先级继承 (priority inheritance)
 * - 超时等待
 */
typedef struct mutex
{
    kobject_t kobj;          //!< 内核对象
    thread_t *holder;        //!< 当前持有者 (NULL = 空闲)
    slist_head_t wait_list;  //!< 等待队列 (按优先级降序排列)
    int saved_prio;          //!< 持有者加锁时的优先级
} mutex_t;

/**
 * @brief 初始化静态分配的互斥锁
 */
void mutex_init(mutex_t *mutex);

/**
 * @brief 动态创建互斥锁
 */
mutex_t *mutex_create(void);

/**
 * @brief 创建/打开命名互斥锁（跨进程共享）
 *
 * 若 @p name 已注册为 mutex 类型，则返回已存在的 mutex（引用计数+1），
 * 并通过 @p existed 告知调用者。
 *
 * @param name    名称（最多 31 字符），用作全局标识
 * @param existed 输出：TRUE=对象已存在（打开），FALSE=新创建（可用于失败清理判断）
 * @return 成功返回互斥锁指针，失败返回 NULL
 */
mutex_t *mutex_create_named(const char *name, bool_t *existed);

/**
 * @brief 锁定互斥锁 (无超时，永久等待)
 *
 * @return 0 成功，-EDEADLK 死锁
 */
int mutex_lock(mutex_t *mutex);

/**
 * @brief 带超时的锁定互斥锁（毫秒）
 *
 * @param timeout_ms 超时时间 (毫秒)。0=不等待，WAIT_FOREVER=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EDEADLK 死锁
 */
int mutex_lock_timeout(mutex_t *mutex, umword_t timeout_ms);

/**
 * @brief 带超时的锁定互斥锁（纳秒）
 *
 * @param timeout_ns 超时时间 (纳秒)。0=不等待，WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EDEADLK 死锁
 */
int mutex_lock_timeout_ns(mutex_t *mutex, uint64_t timeout_ns);

/**
 * @brief 尝试锁定互斥锁 (非阻塞)
 *
 * @return 0 成功，-EBUSY 已被持有
 */
int mutex_trylock(mutex_t *mutex);

/**
 * @brief 解锁互斥锁
 *
 * @return 0 成功，-EPERM 不是持有者
 */
int mutex_unlock(mutex_t *mutex);

/**
 * @brief 销毁动态创建的互斥锁
 */
void mutex_destroy(mutex_t *mutex);

/**
 * @brief 释放线程在 task 中持有的所有互斥锁
 *
 * 遍历 task 的 sync_table，对每个被 th 持有的 mutex，
 * 唤醒所有等待者并将 holder 置 NULL。
 * 由 thread_release 在 zombie 回收时调用。
 */
bool_t mutex_cleanup_for_thread(struct task *tk, struct thread *th);
