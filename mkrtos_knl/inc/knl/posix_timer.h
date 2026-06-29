/**
 * @file posix_timer.h
 * @author ATShining (1358745329@qq.com)
 * @brief POSIX 定时器 — 用户态 timer_create/settime/gettime/delete/getoverrun 的内核实现
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 基于内核高精度软件定时器 mk_timer_t，提供 POSIX 兼容的定时器接口。
 *
 * 通知机制:
 * - 本 RTOS 无 POSIX 信号，采用内联信号量 (sem_count + wait_list) 替代。
 * - ISR 回调中通过 mk_thread_schedule_defer() 安全唤醒等待线程。
 * - 用户态通过 timer_wait() 阻塞等待定时器到期通知。
 */

#pragma once

#include <types.h>
#include <kobject.h>
#include <timer.h>
#include <slist.h>

/* 与用户态 unistd.h 中的 struct itimerspec 二进制兼容 */
struct itimerspec {
    long it_interval_tv_sec;   /**< 周期: 秒   */
    long it_interval_tv_nsec;  /**< 周期: 纳秒 */
    long it_value_tv_sec;      /**< 首次到期: 秒   */
    long it_value_tv_nsec;     /**< 首次到期: 纳秒 */
};

/** timer_settime flags: 使用绝对时间 */
#define MK_TIMER_ABSTIME  1

/**
 * @brief POSIX 定时器结构体
 *
 * 嵌入 kobject 用于 handle 管理，内嵌 mk_timer_t 使用内核高精度软件定时器。
 * ISR 回调通过内联信号量字段安全通知阻塞中的用户线程。
 *
 * 生命周期: timer_create → timer_settime (可多次) → timer_delete
 */
typedef struct mk_posix_timer {
    mk_kobject_t    kobj;           /**< 内核对象 (handle 管理, 引用计数) */
    mk_timer_t      timer;          /**< 内核高精度软件定时器 (嵌入使用) */
    int          clock_id;       /**< CLOCK_REALTIME(0) 或 CLOCK_MONOTONIC(1) */
    int          overrun;        /**< 过期计数 (timer_getoverrun 查询并清零) */
    int          flags;          /**< 当前 arm 标志 (0 或 MK_TIMER_ABSTIME) */
    uint64_t     interval_ns;    /**< 周期间隔 (0 = one-shot) */
    uint64_t     value_ns;       /**< 此次 arm 的到期时间（单调时间基准） */
    /* ---- 通知机制: 内联信号量 ---- */
    int          sem_count;      /**< 信号量计数 (初始 0, 每次到期 +1) */
    mk_slist_head_t wait_list;      /**< 等待队列 (按优先级降序) */
} mk_posix_timer_t;

/* ================================================================
 * 公共 API — 供 syscalls.c 调用
 * ================================================================ */

/**
 * @brief 创建 POSIX 定时器
 * @param clock_id  CLOCK_REALTIME 或 CLOCK_MONOTONIC
 * @return 成功返回 mk_posix_timer_t*，失败返回 NULL
 */
mk_posix_timer_t *mk_posix_timer_create(int clock_id);

/**
 * @brief 设置/武装定时器
 *
 * 若 value->it_value 为 {0,0}，则解除武装（停止定时器但不删除）。
 *
 * @param pt      定时器
 * @param flags   0 或 MK_TIMER_ABSTIME
 * @param value   新的定时器规格（用户态指针，内核直接读取）
 * @param ovalue  输出旧的定时器规格（可为 NULL）
 * @return 0 成功，负值为错误码
 */
int mk_posix_timer_settime(mk_posix_timer_t *pt, int flags,
                         const struct itimerspec *value,
                         struct itimerspec *ovalue);

/**
 * @brief 获取定时器剩余时间
 * @param pt   定时器
 * @param curr 输出当前定时器规格（用户态指针）
 * @return 0 成功，负值为错误码
 */
int mk_posix_timer_gettime(mk_posix_timer_t *pt, struct itimerspec *curr);

/**
 * @brief 删除定时器
 *
 * 停止底层定时器，唤醒所有等待者（返回 -EIDRM），
 * 从全局 kobject 列表移除，释放内存。
 *
 * @param pt 定时器
 * @return 0 成功，负值为错误码
 */
int mk_posix_timer_delete(mk_posix_timer_t *pt);

/**
 * @brief 查询并清零超限计数
 * @param pt 定时器
 * @return >=0 超限次数（本次查询前累积的）
 */
int mk_posix_timer_getoverrun(mk_posix_timer_t *pt);

/**
 * @brief 阻塞等待定时器到期通知
 *
 * 若 sem_count > 0 则立即消耗一个计数返回；
 * 否则阻塞当前线程直到定时器到期或超时。
 *
 * @param pt         定时器
 * @param timeout_ns 等待超时纳秒数。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功收到通知，-ETIMEDOUT 超时，-EIDRM 定时器已删除
 */
int mk_posix_timer_wait(mk_posix_timer_t *pt, uint64_t timeout_ns);
