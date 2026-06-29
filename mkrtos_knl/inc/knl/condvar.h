/**
 * @file condvar.h
 * @author ATShining (1358745329@qq.com)
 * @brief 条件变量 — Mesa 语义，支持超时等待和 ISR 安全唤醒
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

struct mk_mutex;
typedef struct mk_mutex mk_mutex_t;

/**
 * @brief 条件变量结构体
 *
 * Mesa 语义条件变量，支持：
 * - 与 mutex 配合使用（wait 时原子释放 mutex，唤醒后重新获取）
 * - 超时等待（毫秒/纳秒精度）
 * - 优先级排序的等待队列
 * - signal（唤醒一个）/ broadcast（唤醒全部）
 * - ISR 安全的 signal/broadcast
 */
typedef struct mk_condvar
{
    mk_kobject_t kobj;          //!< 内核对象
    mk_slist_head_t wait_list;  //!< 等待队列 (按优先级降序排列)
} mk_condvar_t;

/**
 * @brief 初始化静态分配的条件变量
 */
void mk_condvar_init(mk_condvar_t *cv);

/**
 * @brief 动态创建条件变量
 *
 * @return 成功返回条件变量指针，失败返回 NULL
 */
mk_condvar_t *mk_condvar_create(void);

/**
 * @brief 创建/打开命名条件变量（跨进程共享）
 *
 * 若 @p name 已注册为 condvar 类型，则返回已存在的 condvar（引用计数+1），
 * 并通过 @p existed 告知调用者。
 *
 * @param name    名称（最多 31 字符），用作全局标识
 * @param existed 输出：TRUE=对象已存在（打开），FALSE=新创建
 * @return 成功返回条件变量指针，失败返回 NULL
 */
mk_condvar_t *mk_condvar_create_named(const char *name, bool_t *existed);

/**
 * @brief 等待条件变量（永久等待）
 *
 * 调用者必须已持有 @p mtx。此函数原子性地：
 * 1. 释放 @p mtx
 * 2. 阻塞当前线程直到被 signal/broadcast 唤醒
 * 3. 重新获取 @p mtx
 *
 * @param cv  条件变量
 * @param mtx 互斥锁（当前线程必须已持有）
 * @return 0 成功，-EPERM 未持有 mutex，-EIDRM 条件变量已销毁
 */
int mk_condvar_wait(mk_condvar_t *cv, mk_mutex_t *mtx);

/**
 * @brief 等待条件变量，带毫秒超时
 *
 * @param timeout_ms 超时时间 (毫秒)。0=不等待，MK_WAIT_FOREVER=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EPERM 未持有 mutex，-EIDRM 已销毁
 */
int mk_condvar_wait_timeout(mk_condvar_t *cv, mk_mutex_t *mtx, umword_t timeout_ms);

/**
 * @brief 等待条件变量，带纳秒超时
 *
 * @param timeout_ns 超时时间 (纳秒)。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EPERM 未持有 mutex，-EIDRM 已销毁
 */
int mk_condvar_wait_timeout_ns(mk_condvar_t *cv, mk_mutex_t *mtx, uint64_t timeout_ns);

/**
 * @brief 唤醒等待队列中最高优先级的线程（线程上下文）
 *
 * 若有等待者被唤醒且其优先级高于当前线程，触发上下文切换。
 * 仅在线程上下文中安全调用，使用直接上下文切换。
 * ISR 中请使用 mk_condvar_signal_from_isr()。
 *
 * @return 0 成功（包括无等待者的 no-op 情况）
 */
int mk_condvar_signal(mk_condvar_t *cv);

/**
 * @brief 唤醒等待队列中所有线程（线程上下文）
 *
 * 若有被唤醒线程优先级高于当前线程，触发上下文切换。
 * 仅在线程上下文中安全调用，使用直接上下文切换。
 * ISR 中请使用 mk_condvar_broadcast_from_isr()。
 *
 * @return 0 成功（包括无等待者的 no-op 情况）
 */
int mk_condvar_broadcast(mk_condvar_t *cv);

/**
 * @brief 唤醒等待队列中最高优先级的线程（ISR 上下文）
 *
 * 与 mk_condvar_signal() 功能相同，但使用 PendSV 延迟上下文切换，
 * 可安全地在 ISR 上下文中调用。
 *
 * @return 0 成功
 */
int mk_condvar_signal_from_isr(mk_condvar_t *cv);

/**
 * @brief 唤醒等待队列中所有线程（ISR 上下文）
 *
 * 与 mk_condvar_broadcast() 功能相同，但使用 PendSV 延迟上下文切换，
 * 可安全地在 ISR 上下文中调用。
 *
 * @return 0 成功
 */
int mk_condvar_broadcast_from_isr(mk_condvar_t *cv);

/**
 * @brief 销毁动态创建的条件变量
 *
 * 唤醒所有等待者（它们将收到 -EIDRM），并从全局对象列表移除。
 * 仅对 mk_condvar_create 创建的条件变量有效。
 */
void mk_condvar_destroy(mk_condvar_t *cv);
