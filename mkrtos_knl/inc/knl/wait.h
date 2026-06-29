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
 *  - mk_schedule_timeout():  阻塞当前线程指定 ticks 数
 *  - mk_wait_queue_t:        通用等待队列
 *  - mk_wake_up / mk_wake_up_all: 唤醒等待者
 *  - MK_WAIT_EVENT / MK_WAIT_EVENT_TIMEOUT: 条件等待宏
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <thread.h>
#include <cpulock.h>
#include <err.h>
#include <arch.h>

/**
 * @brief 通用等待队列 (FIFO)
 *
 * 线程通过 MK_WAIT_EVENT_TIMEOUT 阻塞在等待队列上，
 * 由 mk_wake_up / mk_wake_up_all 唤醒。
 */
typedef struct mk_wait_queue
{
    mk_slist_head_t wait_list; //!< 等待者链表 (通过 mk_thread_t.wait_node 链接)
} mk_wait_queue_t;

/**
 * @brief 初始化等待队列
 */
static inline void mk_wait_queue_init(mk_wait_queue_t *wq)
{
    mk_slist_init(&wq->wait_list);
}

/**
 * @brief [废弃] 阻塞当前线程，最多 @p ticks 个系统 tick
 *
 * @deprecated 新代码请直接使用 mk_schedule_timeout_ns()。
 *             此函数仅作为 tick → ns 转换兼容层保留，
 *             供尚未迁移的内部调用方（workqueue 等）使用。
 *
 * @param ticks 等待的 tick 数。0 = 不等待，MK_WAIT_FOREVER = 永久等待
 * @return >0  被外部事件提前唤醒（值无意义）
 * @return 0   超时到期
 * @return -EINTR     被 mk_thread_signal_wakeup 信号唤醒
 * @return -ECANCELED 被 mk_thread_force_wakeup 强制唤醒
 *
 * @note 内部调用 mk_schedule_timeout_ns，精度受 ticks 粒度限制。
 *       需要纳秒精度请使用 mk_schedule_timeout_ns。
 */
mword_t mk_schedule_timeout(umword_t ticks);

/**
 * @brief 阻塞当前线程，最多 @p timeout_ns 纳秒
 *
 * @param timeout_ns 等待的纳秒数。0 = 不等待，MK_WAIT_FOREVER_NS = 永久等待
 * @return >0  被外部事件提前唤醒时的剩余纳秒数
 * @return 0   超时到期
 * @return -EINTR     被 mk_thread_signal_wakeup 信号唤醒
 * @return -ECANCELED 被 mk_thread_force_wakeup 强制唤醒
 *
 * @note 基于高精度 mk_timer_t，精度为纳秒级。
 *       必须在线程上下文调用，内部持有 cpulock。
 */
int64_t mk_schedule_timeout_ns(uint64_t timeout_ns);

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
 *       调用者根据返回值决定是否需要 mk_thread_schedule()。
 */
bool_t mk_wake_up(mk_wait_queue_t *wq);

/**
 * @brief 唤醒等待队列中的所有等待者
 *
 * @return TRUE  至少有一个被唤醒线程需要上下文切换
 * @return FALSE 无需重新调度
 *
 * @note 可在线程或 ISR 上下文安全调用。对空队列为无操作。
 */
bool_t mk_wake_up_all(mk_wait_queue_t *wq);

/**
 * @brief 内部辅助：将当前线程加入等待队列并阻塞（tick 版本）
 *
 * @param wq            等待队列
 * @param timeout_ticks 超时 tick 数，0 = 不等待，MK_WAIT_FOREVER = 永久等待
 * @return 同 mk_schedule_timeout
 */
mword_t __mk_wait_event_sleep(mk_wait_queue_t *wq, umword_t timeout_ticks);

/**
 * @brief 内部辅助：将当前线程加入等待队列并阻塞（纳秒版本）
 *
 * @param wq          等待队列
 * @param timeout_ns  超时纳秒数，0 = 不等待，MK_WAIT_FOREVER_NS = 永久等待
 * @return 同 mk_schedule_timeout_ns
 */
int64_t __mk_wait_event_sleep_ns(mk_wait_queue_t *wq, uint64_t timeout_ns);

/**
 * @brief 等待条件为真，带超时（tick 版本）
 *
 * 用法:
 *   mword_t ret = MK_WAIT_EVENT_TIMEOUT(&wq, data_ready, 100);
 *   if (ret == 0) { ... 超时处理 ... }
 *   if (ret < 0) { ... 异常唤醒 ... }
 *
 * @param wq            要等待的队列
 * @param condition     可反复求值的布尔表达式
 * @param timeout_ticks 最大等待 tick 数。0=不等待，MK_WAIT_FOREVER=永久等待
 * @return              >0 条件为真，0 超时，<0 异常唤醒
 */
#define MK_WAIT_EVENT_TIMEOUT(wq, condition, timeout_ticks)         \
    ({                                                           \
        mword_t __ret;                                           \
        umword_t __toval = (umword_t)(timeout_ticks);            \
        if (__toval == 0) {                                      \
            /* 不等待：仅检查一次条件 */                            \
            __ret = (condition) ? 1 : 0;                         \
        } else if (__toval == MK_WAIT_FOREVER) {                    \
            /* 永久等待直到条件为真或异常唤醒 */                     \
            __ret = 1;                                           \
            while (!(condition) && __ret > 0)                    \
                __ret = __mk_wait_event_sleep(wq, MK_WAIT_FOREVER);    \
        } else {                                                 \
            /* 有限超时，跟踪剩余 tick */                          \
            __ret = (mword_t)__toval;                            \
            while (!(condition) && __ret > 0)                    \
                __ret = __mk_wait_event_sleep(wq, (umword_t)__ret); \
        }                                                        \
        __ret;                                                   \
    })

/**
 * @brief 等待条件为真，带纳秒超时
 *
 * 基于高精度 mk_timer_t，超时精度为纳秒级。
 *
 * 用法:
 *   mword_t ret = MK_WAIT_EVENT_TIMEOUT_NS(&wq, data_ready, 500000);
 *   if (ret == 0) { ... 超时处理 ... }
 *   if (ret < 0) { ... 异常唤醒 ... }
 *
 * @param wq          要等待的队列
 * @param condition   可反复求值的布尔表达式
 * @param timeout_ns  最大等待纳秒数。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return            >0 条件为真，0 超时，<0 异常唤醒
 */
#define MK_WAIT_EVENT_TIMEOUT_NS(wq, condition, timeout_ns)            \
    ({                                                              \
        int64_t __ret = 0;                                          \
        uint64_t __toval = (uint64_t)(timeout_ns);                  \
        if (__toval == 0) {                                         \
            /* 不等待：仅检查一次条件 */                               \
            __ret = (condition) ? 1 : 0;                            \
        } else if (__toval == MK_WAIT_FOREVER_NS) {                    \
            /* 永久等待直到条件为真或异常唤醒 */                        \
            while (!(condition))                                    \
                __ret = __mk_wait_event_sleep_ns(wq, MK_WAIT_FOREVER_NS); \
        } else {                                                    \
            /* 有限超时，基于绝对 deadline 跟踪剩余时间 */              \
            uint64_t __deadline = mk_time_now_ns() + __toval;          \
            while (!(condition)) {                                  \
                uint64_t __now = mk_time_now_ns();                     \
                uint64_t __rem = (__deadline > __now)               \
                                 ? (__deadline - __now) : 0;        \
                if (__rem == 0) { __ret = 0; break; }               \
                __ret = __mk_wait_event_sleep_ns(wq, __rem);           \
                if (__ret <= 0) break;                              \
            }                                                       \
        }                                                           \
        __ret;                                                      \
    })

/**
 * @brief 等待条件为真 (永久等待)
 */
#define MK_WAIT_EVENT(wq, condition) \
    MK_WAIT_EVENT_TIMEOUT(wq, condition, MK_WAIT_FOREVER)

/**
 * @brief 向指定线程发送信号唤醒
 *
 * 将线程从任意等待状态中唤醒，设置状态为 MK_THREAD_READY | MK_THREAD_WAKEUP_SIGNAL。
 * mk_schedule_timeout 被唤醒后返回 -EINTR。
 *
 * @param th 目标线程
 * @return TRUE  需上下文切换
 * @return FALSE 无需切换
 *
 * @note 可在线程或 ISR 上下文安全调用。
 *       调用者根据返回值决定是否需要 mk_thread_schedule()。
 */
bool_t mk_thread_signal_wakeup(mk_thread_t *th);

/**
 * @brief 强制唤醒指定线程
 *
 * 将线程从任意等待状态中强制唤醒，设置状态为 MK_THREAD_READY | MK_THREAD_WAKEUP_FORCE。
 * mk_schedule_timeout 被唤醒后返回 -ECANCELED。
 * 通常用于线程死亡或对象销毁时，取消所有等待操作。
 *
 * @param th 目标线程
 * @return TRUE  需上下文切换
 * @return FALSE 无需切换
 *
 * @note 可在线程或 ISR 上下文安全调用。
 */
bool_t mk_thread_force_wakeup(mk_thread_t *th);

/* ================================================================
 * 优先级排序等待队列 — 供信号量、消息队列等同步原语复用
 * ================================================================ */

/**
 * @brief 将线程按优先级降序插入等待队列（高优先级在前）
 *
 * @param head 等待队列头（通过 mk_thread_t.wait_node 链接）
 * @param th   待插入的线程
 *
 * @note 必须在 cpulock 保护下调用。
 *       优先级数值越大 = 优先级越高，最大者在最前面。
 */
void mk_wait_add_waiter_prio(mk_slist_head_t *head, mk_thread_t *th);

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
 *       调用者负责在适当上下文执行 mk_thread_schedule() 或
 *       mk_thread_schedule_defer()。
 */
mk_thread_t *mk_wait_wake_highest_prio(mk_slist_head_t *head, bool_t *need_resched);
