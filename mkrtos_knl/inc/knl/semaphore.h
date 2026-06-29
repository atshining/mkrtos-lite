/**
 * @file semaphore.h
 * @author ATShining (1358745329@qq.com)
 * @brief 计数信号量 — 支持超时等待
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
 * @brief 信号量结构体
 *
 * 计数信号量，支持：
 * - 任意线程 post（无所有权）
 * - 超时等待
 * - 优先级排序的等待队列
 */
typedef struct mk_semaphore
{
    mk_kobject_t kobj;          //!< 内核对象
    int count;               //!< 当前可用资源计数
    int max_count;           //!< 最大计数值
    mk_slist_head_t wait_list;  //!< 等待队列 (按优先级降序排列)
} mk_semaphore_t;

/**
 * @brief 初始化静态分配的信号量
 *
 * @param sem           信号量指针
 * @param initial_count 初始计数值
 * @param max_count     最大计数值
 */
void mk_sem_init(mk_semaphore_t *sem, int initial_count, int max_count);

/**
 * @brief 动态创建信号量
 *
 * @param initial_count 初始计数值
 * @param max_count     最大计数值
 * @return 成功返回信号量指针，失败返回 NULL
 */
mk_semaphore_t *mk_sem_create(int initial_count, int max_count);

/**
 * @brief 创建/打开命名信号量（跨进程共享）
 *
 * 若 @p name 已注册为 semaphore 类型，则返回已存在的信号量（引用计数+1），
 * 并通过 @p existed 告知调用者。
 *
 * @param name           名称（最多 31 字符），用作全局标识
 * @param initial_count  初始计数值
 * @param max_count      最大计数值
 * @param existed        输出：TRUE=对象已存在，FALSE=新创建
 * @return 成功返回信号量指针，失败返回 NULL
 */
mk_semaphore_t *mk_sem_create_named(const char *name, int initial_count, int max_count,
                               bool_t *existed);

/**
 * @brief P 操作 — 等待信号量 (无超时，永久等待)
 *
 * 若 count > 0 则递减并立即返回，否则阻塞当前线程直到被 post 唤醒。
 *
 * @return 0 成功
 */
int mk_sem_wait(mk_semaphore_t *sem);

/**
 * @brief P 操作 — 等待信号量，带超时（毫秒）
 *
 * @param timeout_ms 超时时间 (毫秒)。0=不等待，MK_WAIT_FOREVER=永久等待
 * @return 0 成功，-ETIMEDOUT 超时
 */
int mk_sem_wait_timeout(mk_semaphore_t *sem, umword_t timeout_ms);

/**
 * @brief P 操作 — 等待信号量，带纳秒超时
 *
 * @param timeout_ns 超时时间 (纳秒)。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-ETIMEDOUT 超时
 */
int mk_sem_wait_timeout_ns(mk_semaphore_t *sem, uint64_t timeout_ns);

/**
 * @brief P 操作 — 尝试等待信号量 (非阻塞)
 *
 * 若 count > 0 则递减并返回 0，否则立即返回 -EAGAIN。
 *
 * @return 0 成功，-EAGAIN 计数不足
 */
int mk_sem_trywait(mk_semaphore_t *sem);

/**
 * @brief V 操作 — 释放信号量（线程上下文）
 *
 * 递增计数。若等待队列非空，则唤醒最高优先级等待者。
 * 任意线程均可调用，无需持有信号量。
 *
 * 仅在线程上下文中安全调用，使用直接上下文切换。
 * ISR 中请使用 mk_sem_post_from_isr()。
 *
 * @return 0 成功，-EOVERFLOW 已达最大计数
 */
int mk_sem_post(mk_semaphore_t *sem);

/**
 * @brief V 操作 — 释放信号量（ISR 上下文）
 *
 * 与 mk_sem_post() 功能相同，但使用 PendSV 延迟上下文切换，
 * 可安全地在 ISR 上下文中调用。
 *
 * @return 0 成功，-EOVERFLOW 已达最大计数
 */
int mk_sem_post_from_isr(mk_semaphore_t *sem);

/**
 * @brief 销毁动态创建的信号量
 *
 * 唤醒所有等待者，清空计数器，并从全局对象列表移除。
 * 仅对 mk_sem_create 创建的信号量有效。
 */
void mk_sem_destroy(mk_semaphore_t *sem);

/**
 * @brief 查询当前计数值
 *
 * @return 当前可用资源计数
 */
int mk_sem_get_count(mk_semaphore_t *sem);
