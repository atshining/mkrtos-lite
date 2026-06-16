/**
 * @file wait.h
 * @author ATShining (1358745329@qq.com)
 * @brief 通用等待队列与超时等待 API
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 提供:
 *  - schedule_timeout():  阻塞当前线程指定 ticks 数
 *  - wait_queue_t:        通用等待队列
 *  - wake_up / wake_up_all: 唤醒等待者
 *  - wait_event / wait_event_timeout: 条件等待宏
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <thread.h>
#include <cpulock.h>

/**
 * @brief 通用等待队列 (FIFO)
 *
 * 线程通过 wait_event_timeout 阻塞在等待队列上，
 * 由 wake_up / wake_up_all 唤醒。
 */
typedef struct wait_queue
{
    slist_head_t wait_list; //!< 等待者链表 (通过 thread_t.wait_node 链接)
} wait_queue_t;

/**
 * @brief 初始化等待队列
 */
static inline void wait_queue_init(wait_queue_t *wq)
{
    slist_init(&wq->wait_list);
}

/**
 * @brief 阻塞当前线程，最多 @p ticks 个系统 tick
 *
 * @param ticks 等待的 tick 数。0 = 永久等待（仅能被 wake_up/mutex_unlock 唤醒）
 * @return >0 被外部事件提前唤醒时的剩余 tick 数，0 表示超时到期
 *
 * @note 必须在线程上下文调用，内部持有 cpulock。
 *       调用者若已持有 cpulock 也不影响（嵌套 cli 安全）。
 *       不直接调用 thread_schedule 而是通过 PendSV 完成上下文切换。
 */
umword_t schedule_timeout(umword_t ticks);

/**
 * @brief 唤醒等待队列中的第一个等待者 (FIFO)
 *
 * 取消等待者可能存在的超时，将其加入就绪队列。
 * 若被唤醒线程优先级高于当前线程，触发重调度。
 *
 * @return TRUE  需要上下文切换（被唤醒线程优先级更高）
 * @return FALSE 无需重新调度
 *
 * @note 可在线程或 ISR 上下文安全调用。对空队列为无操作。
 *       调用者根据返回值决定是否需要 thread_schedule()。
 */
bool_t wake_up(wait_queue_t *wq);

/**
 * @brief 唤醒等待队列中的所有等待者
 *
 * @return TRUE  至少有一个被唤醒线程需要上下文切换
 * @return FALSE 无需重新调度
 *
 * @note 可在线程或 ISR 上下文安全调用。对空队列为无操作。
 */
bool_t wake_up_all(wait_queue_t *wq);

/**
 * @brief 内部辅助：将当前线程加入等待队列并阻塞
 *
 * @param wq            等待队列
 * @param timeout_ticks 超时 tick 数，0 = 无超时
 * @return              剩余 tick 数（0 = 超时到期）
 */
umword_t __wait_event_sleep(wait_queue_t *wq, umword_t timeout_ticks);

/**
 * @brief 等待条件为真，带超时
 *
 * 用法:
 *   umword_t ret = wait_event_timeout(&wq, data_ready, 100);
 *   if (ret == 0) { ... 超时处理 ... }
 *
 * @param wq            要等待的队列
 * @param condition     可反复求值的布尔表达式
 * @param timeout_ticks 最大等待 tick 数
 * @return              >0 表示条件为真（剩余 tick 数），0 表示超时
 */
#define wait_event_timeout(wq, condition, timeout_ticks)         \
    ({                                                           \
        umword_t __ret = (timeout_ticks);                        \
        while (!(condition) && __ret > 0)                        \
            __ret = __wait_event_sleep(wq, __ret);               \
        __ret;                                                   \
    })

/**
 * @brief 等待条件为真 (无限等待)
 */
#define wait_event(wq, condition) \
    wait_event_timeout(wq, condition, 0)

/* ================================================================
 * 优先级排序等待队列 — 供信号量、消息队列等同步原语复用
 * ================================================================ */

/**
 * @brief 将线程按优先级降序插入等待队列（高优先级在前）
 *
 * @param head 等待队列头（通过 thread_t.wait_node 链接）
 * @param th   待插入的线程
 *
 * @note 必须在 cpulock 保护下调用。
 *       优先级数值越大 = 优先级越高，最大者在最前面。
 */
void wait_add_waiter_prio(slist_head_t *head, thread_t *th);

/**
 * @brief 唤醒等待队列中最高优先级的线程
 *
 * 从等待队列头部取出最高优先级线程，取消其超时定时器，
 * 加入就绪队列，并判断是否需要重新调度。
 *
 * @param head         等待队列头
 * @param need_resched 输出：是否需要上下文切换
 * @return 被唤醒的线程指针，队列为空则返回 NULL
 *
 * @note 必须在 cpulock 保护下调用。
 *       调用者负责在适当上下文执行 thread_schedule() 或
 *       thread_schedule_defer()。
 */
thread_t *wait_wake_highest_prio(slist_head_t *head, bool_t *need_resched);
