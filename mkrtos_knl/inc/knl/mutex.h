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

/* mutex 类型 */
#define MK_MUTEX_NORMAL      0
#define MK_MUTEX_RECURSIVE   1
#define MK_MUTEX_ERRORCHECK  2

/**
 * @brief 互斥锁结构体
 *
 * 支持三种类型：
 * - MK_MUTEX_NORMAL:     非递归，重入 → -EDEADLK
 * - MK_MUTEX_RECURSIVE:  递归锁，同一线程可多次加锁
 * - MK_MUTEX_ERRORCHECK: 错误检查，重入 → -EDEADLK，非持有者解锁 → -EPERM
 *
 * 所有类型均支持优先级继承和超时等待。
 */
typedef struct mk_mutex
{
    mk_kobject_t kobj;          //!< 内核对象
    mk_thread_t *holder;        //!< 当前持有者 (NULL = 空闲)
    mk_slist_head_t wait_list;  //!< 等待队列 (按优先级降序排列)
    int saved_prio;          //!< 持有者加锁时的优先级
    int lock_count;          //!< 递归锁计数 (0=unlocked, >=1=已加锁次数)
    int type;                //!< 锁类型: MK_MUTEX_NORMAL / MK_MUTEX_RECURSIVE / MK_MUTEX_ERRORCHECK
} mk_mutex_t;

/**
 * @brief 初始化静态分配的互斥锁（默认 NORMAL 类型）
 */
void mk_mutex_init(mk_mutex_t *mutex);

/**
 * @brief 初始化静态分配的指定类型互斥锁
 */
void mk_mutex_init_typed(mk_mutex_t *mutex, int type);

/**
 * @brief 动态创建互斥锁（默认 NORMAL 类型）
 */
mk_mutex_t *mk_mutex_create(void);

/**
 * @brief 动态创建指定类型的互斥锁
 *
 * @param type MK_MUTEX_NORMAL / MK_MUTEX_RECURSIVE / MK_MUTEX_ERRORCHECK
 */
mk_mutex_t *mk_mutex_create_typed(int type);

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
mk_mutex_t *mk_mutex_create_named(const char *name, bool_t *existed);

/**
 * @brief 锁定互斥锁 (无超时，永久等待)
 *
 * @return 0 成功，-EDEADLK 死锁
 */
int mk_mutex_lock(mk_mutex_t *mutex);

/**
 * @brief 带超时的锁定互斥锁（毫秒）
 *
 * @param timeout_ms 超时时间 (毫秒)。0=不等待，MK_WAIT_FOREVER=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EDEADLK 死锁
 */
int mk_mutex_lock_timeout(mk_mutex_t *mutex, umword_t timeout_ms);

/**
 * @brief 带超时的锁定互斥锁（纳秒）
 *
 * @param timeout_ns 超时时间 (纳秒)。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EDEADLK 死锁
 */
int mk_mutex_lock_timeout_ns(mk_mutex_t *mutex, uint64_t timeout_ns);

/**
 * @brief 尝试锁定互斥锁 (非阻塞)
 *
 * @return 0 成功，-EBUSY 已被持有
 */
int mk_mutex_trylock(mk_mutex_t *mutex);

/**
 * @brief 解锁互斥锁
 *
 * @return 0 成功，-EPERM 不是持有者
 */
int mk_mutex_unlock(mk_mutex_t *mutex);

/**
 * @brief 销毁动态创建的互斥锁
 */
void mk_mutex_destroy(mk_mutex_t *mutex);

/**
 * @brief 释放线程在 task 中持有的所有互斥锁
 *
 * 遍历 task 的 sync_table，对每个被 th 持有的 mutex，
 * 唤醒所有等待者并将 holder 置 NULL。
 * 由 thread_release 在 zombie 回收时调用。
 */
bool_t mk_mutex_cleanup_for_thread(struct mk_task *tk, struct mk_thread *th);
