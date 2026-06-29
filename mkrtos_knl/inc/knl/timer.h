/**
 * @file timer.h
 * @author ATShining (1358745329@qq.com)
 * @brief 高精度软件定时器模块 — 基于 SysTick 的 ns 级定时器
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 提供基于 64-bit 纳秒时间基准的软件定时器，支持:
 * - 单次定时器 (one-shot)
 * - 周期定时器 (periodic)
 * - 在 SysTick ISR 上下文中执行回调（关中断环境）
 *
 * mk_timer_t 设计为嵌入用户结构体中使用，类似 mk_sched_t 嵌入 mk_thread_t。
 *
 * @warning 回调限制
 * - 回调在 SysTick ISR 上下文中执行（关中断），必须简短。
 * - 周期定时器的回调耗时不应超过其周期，否则后续触发会推迟。
 * - 回调中调用 mk_timer_start(self, 0) 会导致同一 ISR 调用中立即
 *   再次触发，需确保有终止条件，否则形成无限循环。
 * - 回调中调用 mk_timer_stop(self) 或 mk_timer_start(self, non-zero)
 *   是安全的，且被正确处理。
 */

#pragma once

#include <types.h>
#include <slist.h>

/* ================================================================
 * 类型定义
 * ================================================================ */

struct mk_timer;
/**
 * @brief 定时器回调函数类型
 * @param timer 触发的定时器
 * @param arg   回调参数（mk_timer_init 时设置）
 * @return TRUE  需要上下文切换（如回调中唤醒了更高优先级线程）
 * @return FALSE 不需要上下文切换
 */
typedef bool_t (*mk_timer_callback_t)(struct mk_timer *timer, void *arg);

/** 定时器状态 */
enum mk_timer_state {
    MK_TIMER_STOPPED = 0,  /**< 未激活 */
    MK_TIMER_RUNNING = 1,  /**< 运行中，在定时器链表中 */
    MK_TIMER_FIRED   = 2,  /**< 回调正在执行（防重入保护） */
};

/** 软件定时器结构体（嵌入用户结构体使用） */
typedef struct __attribute__((aligned(8))) mk_timer {
    mk_slist_head_t      node;       /**< 定时器链表节点（按 expiry_ns 升序） */
    uint64_t          expiry_ns;  /**< 绝对到期时间（ns） */
    uint64_t          period_ns;  /**< 周期（0 = 单次，>0 = 周期） */
    mk_timer_callback_t  callback;   /**< 回调函数 */
    void             *arg;        /**< 回调参数 */
    enum mk_timer_state  state;      /**< 当前状态 */
} mk_timer_t;

/* ================================================================
 * 定时器 API
 * ================================================================ */

/**
 * @brief 初始化定时器对象
 * @param timer    未初始化的定时器
 * @param callback 回调函数（在 SysTick ISR 上下文中调用）
 * @param arg      回调参数
 */
void mk_timer_init(mk_timer_t *timer, mk_timer_callback_t callback, void *arg);

/**
 * @brief 启动单次定时器
 * @param timer      已初始化的定时器
 * @param timeout_ns 超时时间（相对，纳秒）
 *
 * 若定时器已在运行，先停止再重新启动。
 */
void mk_timer_start(mk_timer_t *timer, uint64_t timeout_ns);

/**
 * @brief 启动周期定时器
 * @param timer     已初始化的定时器
 * @param period_ns 周期（纳秒），首次到期为 period_ns 后
 */
void mk_timer_start_periodic(mk_timer_t *timer, uint64_t period_ns);

/**
 * @brief 停止定时器
 * @param timer 运行中的定时器
 *
 * 安全在回调上下文中调用。对已停止的定时器调用为 no-op。
 */
void mk_timer_stop(mk_timer_t *timer);

/**
 * @brief 反初始化定时器，确保安全销毁
 *
 * 从全局链表中移除定时器（若正在运行），将状态重置为 STOPPED。
 * 在释放包含 mk_timer_t 的结构体之前必须调用此函数，
 * 否则遗留节点将导致后续 mk_timer_process_expired() 触发 use-after-free。
 *
 * 对已停止的定时器调用为安全 no-op（内部仅检查并跳过）。
 */
static inline void mk_timer_deinit(mk_timer_t *timer)
{
    mk_timer_stop(timer);
}

/**
 * @brief 查询定时器是否激活
 */
static inline bool_t mk_timer_is_active(mk_timer_t *timer)
{
    return timer->state == MK_TIMER_RUNNING;
}

/* ================================================================
 * 内部接口（由 SysTick ISR 调用）
 * ================================================================ */

/**
 * @brief 处理所有到期的定时器
 * @param now_ns 当前绝对时间（ns），由 ISR 传入以避免重复读取
 * @return TRUE  处理过程中有回调要求上下文切换
 * @return FALSE 无需重新调度
 *
 * 从定时器链表头部遍历，触发所有 expiry_ns <= now_ns 的回调。
 * 周期定时器在回调执行之后重装载（而非之前），使用刷新后的 now_ns
 * 做 catch-up 检查，杜绝回调耗时 ≥ 周期时的同 ISR 重复触发。
 * 单次定时器标记为停止。
 */
bool_t mk_timer_process_expired(uint64_t now_ns);

/**
 * @brief 获取下一个定时器的到期时间
 * @return 最早的到期时间（ns），无定时器则返回 0
 */
uint64_t mk_timer_next_expiry_ns(void);

/**
 * @brief 初始化定时器子系统
 */
void mk_timer_subsys_init(void);

/**
 * @brief 重置定时器子系统 — 强制停止所有定时器
 *
 * 在测试套件之间调用，清理可能残留的定时器节点。
 * 仅在确认无线程挂起在定时器上时调用。
 */
void mk_timer_subsys_reset(void);
