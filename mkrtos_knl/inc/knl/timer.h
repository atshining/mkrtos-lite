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
 * timer_t 设计为嵌入用户结构体中使用，类似 sched_t 嵌入 thread_t。
 */

#pragma once

#include <types.h>
#include <slist.h>

/* ================================================================
 * 类型定义
 * ================================================================ */

struct timer;
typedef void (*timer_callback_t)(struct timer *timer, void *arg);

/** 定时器状态 */
enum timer_state {
    TIMER_STOPPED = 0,  /**< 未激活 */
    TIMER_RUNNING = 1,  /**< 运行中，在定时器链表中 */
    TIMER_FIRED   = 2,  /**< 回调正在执行（防重入保护） */
};

/** 软件定时器结构体（嵌入用户结构体使用） */
typedef struct timer {
    slist_head_t      node;       /**< 定时器链表节点（按 expiry_ns 升序） */
    uint64_t          expiry_ns;  /**< 绝对到期时间（ns） */
    uint64_t          period_ns;  /**< 周期（0 = 单次，>0 = 周期） */
    timer_callback_t  callback;   /**< 回调函数 */
    void             *arg;        /**< 回调参数 */
    enum timer_state  state;      /**< 当前状态 */
} timer_t;

/* ================================================================
 * 定时器 API
 * ================================================================ */

/**
 * @brief 初始化定时器对象
 * @param timer    未初始化的定时器
 * @param callback 回调函数（在 SysTick ISR 上下文中调用）
 * @param arg      回调参数
 */
void timer_init(timer_t *timer, timer_callback_t callback, void *arg);

/**
 * @brief 启动单次定时器
 * @param timer      已初始化的定时器
 * @param timeout_ns 超时时间（相对，纳秒）
 *
 * 若定时器已在运行，先停止再重新启动。
 */
void timer_start(timer_t *timer, uint64_t timeout_ns);

/**
 * @brief 启动周期定时器
 * @param timer     已初始化的定时器
 * @param period_ns 周期（纳秒），首次到期为 period_ns 后
 */
void timer_start_periodic(timer_t *timer, uint64_t period_ns);

/**
 * @brief 停止定时器
 * @param timer 运行中的定时器
 *
 * 安全在回调上下文中调用。对已停止的定时器调用为 no-op。
 */
void timer_stop(timer_t *timer);

/**
 * @brief 查询定时器是否激活
 */
static inline bool_t timer_is_active(timer_t *timer)
{
    return timer->state == TIMER_RUNNING;
}

/* ================================================================
 * 内部接口（由 SysTick ISR 调用）
 * ================================================================ */

/**
 * @brief 处理所有到期的定时器
 * @param now_ns 当前绝对时间（ns），由 ISR 传入以避免重复读取
 *
 * 从定时器链表头部遍历，触发所有 expiry_ns <= now_ns 的回调。
 * 周期定时器自动重装载，单次定时器标记为停止。
 */
void timer_process_expired(uint64_t now_ns);

/**
 * @brief 获取下一个定时器的到期时间
 * @return 最早的到期时间（ns），无定时器则返回 0
 */
uint64_t timer_next_expiry_ns(void);

/**
 * @brief 初始化定时器子系统
 */
void timer_subsys_init(void);
