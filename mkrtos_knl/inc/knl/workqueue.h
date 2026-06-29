/**
 * @file workqueue.h
 * @author ATShining (1358745329@qq.com)
 * @brief 工作队列机制 — 在内核线程上下文中异步执行工作
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 提供:
 *  - mk_workqueue_create / mk_workqueue_init:   创建/静态初始化工作队列
 *  - mk_workqueue_destroy / mk_workqueue_deinit: 销毁/反初始化
 *  - mk_schedule_work / mk_schedule_work_from_isr:       提交工作项立即执行
 *  - mk_schedule_delayed_work / mk_schedule_delayed_work_from_isr: 提交延迟工作
 *  - mk_cancel_work:                                取消待处理/延迟的工作项
 *  - mk_flush_workqueue:                            等待已提交工作完成
 *
 * 每个 workqueue 有一个专用 worker 线程，按 **优先级降序** 处理
 * pending_list 中的工作项（同优先级保持 FIFO）。延迟工作使用内嵌的
 * mk_timer_t，到期时在 SysTick ISR 中将工作移入 pending_list。
 *
 * 使用方式:
 *   struct my_work { mk_work_item_t work; int data; };
 *   void my_func(mk_work_item_t *work) {
 *       struct my_work *mw = container_of(work, struct my_work, work);
 *       ...
 *   }
 *   struct my_work mw;
 *   mk_work_item_init(&mw.work, my_func, 0);
 *   mk_schedule_work(wq, &mw.work);
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <kobject.h>
#include <wait.h>
#include <timer.h>
#include <err.h>

/* ================================================================
 * 类型定义
 * ================================================================ */

struct mk_workqueue;
typedef struct mk_workqueue mk_workqueue_t;

/**
 * @brief 工作项状态
 */
enum mk_work_state {
    MK_WORK_STATE_IDLE = 0,       /**< 未提交 */
    WORK_STATE_PENDING,        /**< 在 pending_list 中等待执行 */
    WORK_STATE_DELAYED,        /**< 定时器激活中，在 delayed_list 中 */
    MK_WORK_STATE_RUNNING,        /**< 正在被 worker 执行 */
    WORK_STATE_CANCELLED,      /**< 已取消（仅 destroy/deinit 时使用） */
};

/**
 * @brief 工作项 — 由调用者嵌入到自己的结构体中
 *
 * 使用 mk_work_item_init() 初始化后，可反复提交到 workqueue。
 * 工作项的生命周期由调用者管理（通常为静态或嵌入在调用者的结构中）。
 */
typedef struct mk_work_item {
    mk_slist_head_t node;               /**< 链表节点（在 pending_list 或 delayed_list 中） */
    struct mk_workqueue *wq;            /**< 所属 workqueue（提交时设置） */
    void (*func)(struct mk_work_item *work); /**< 工作函数 */
    enum mk_work_state state;           /**< 当前状态 */
    int prio;                        /**< 优先级（值越大越优先，同优先级 FIFO） */
    mk_timer_t delay_timer;             /**< 延迟定时器（仅 mk_schedule_delayed_work 使用） */
} mk_work_item_t;

/**
 * @brief 工作队列 — 管理一个 worker 线程和工作项链表
 */
typedef struct mk_workqueue {
    mk_kobject_t kobj;                  /**< 内核对象（首成员） */
    mk_slist_head_t pending_list;       /**< 待执行工作链表（按优先级降序） */
    mk_slist_head_t delayed_list;       /**< 延迟等待链表 */
    mk_thread_t *worker;                /**< 专用 worker 线程 */
    mk_wait_queue_t worker_wq;          /**< worker 空闲时阻塞于此 */
    size_t submit_seq;               /**< 提交序列号（每次 schedule 递增） */
    size_t complete_seq;             /**< 完成序列号（每次完成/取消递增） */
    mk_wait_queue_t flush_wq;           /**< flush 等待者阻塞于此 */
    bool_t destroyed;                /**< 销毁哨兵 */
    bool_t worker_exited;            /**< worker 已退出（销毁同步用） */
    bool_t is_static;                /**< 静态初始化标记（deinit 不释放内存） */
    mk_work_item_t *current_work;       /**< 当前正在执行的工作项（空闲时为 NULL）
                                         用于在 schedule 函数中检测自调度：
                                         仅当 work == wq->current_work 时允许
                                         回调内重新提交自身 */
} mk_workqueue_t;

/* ================================================================
 * 序列号溢出安全比较（内部使用）
 * ================================================================ */

/**
 * @brief 判断序列号 a 是否尚未到达目标 b（溢出安全）
 *
 * 将无符号 size_t 差值转为有符号整数比较，只要差值不超过 INT_MAX
 * 即可正确处理 32 位溢出。工作队列的 submit_seq / complete_seq
 * 差值即"在途工作数"，远小于 INT_MAX。
 */
static inline bool_t seq_not_reached(size_t a, size_t b)
{
    return (int)(a - b) < 0;
}

/* ================================================================
 * API 声明
 * ================================================================ */

/**
 * @brief 初始化工作项
 *
 * @param work 未初始化的工作项（通常嵌入在用户结构体中）
 * @param func 工作函数，接收 mk_work_item_t* 参数
 * @param prio 优先级，值越大越优先执行，同优先级保持 FIFO。0 为默认优先级。
 *
 * @note 必须在任何 schedule/cancel 操作之前调用。
 *       初始化后状态为 MK_WORK_STATE_IDLE。
 */
void mk_work_item_init(mk_work_item_t *work, void (*func)(mk_work_item_t *work), int prio);

/* ================================================================
 * 动态创建 / 销毁
 * ================================================================ */

/**
 * @brief 动态创建工作队列
 *
 * @param name         调试名称（最多 MK_KOBJ_NAME_SIZE-1 字符）
 * @param worker_prio  worker 线程优先级
 * @param stack_size   worker 线程栈大小（字节）
 * @return 成功返回 workqueue 指针，失败返回 NULL
 *
 * @note 创建时会立即启动 worker 线程。
 *       通过 mk_kobject_list_add 注册到全局对象列表。
 */
mk_workqueue_t *mk_workqueue_create(const char *name, int worker_prio, size_t stack_size);

/**
 * @brief 销毁动态创建的工作队列
 *
 * 取消所有待处理和延迟的工作项，唤醒 worker 线程使其退出，
 * 同步等待 worker 退出后释放内存。
 *
 * @param wq 要销毁的工作队列（必须由 mk_workqueue_create 创建）
 *
 * @note 调用者需确保销毁后不再向该 wq 提交工作。
 *       工作项本身不会被释放（由调用者管理生命周期）。
 */
void mk_workqueue_destroy(mk_workqueue_t *wq);

/* ================================================================
 * 静态初始化 / 反初始化
 * ================================================================ */

/**
 * @brief 静态初始化工作队列
 *
 * 使用调用者提供的 mk_workqueue_t 结构体内存进行初始化。
 * worker 线程仍然动态分配（线程栈和 TCB）。
 *
 * @param wq           调用者提供的 mk_workqueue_t 指针
 * @param name         调试名称
 * @param worker_prio  worker 线程优先级
 * @param stack_size   worker 线程栈大小（字节）
 * @return 0 成功，-ENOMEM 线程创建失败
 *
 * @note 与 mk_workqueue_create 不同，wq 由调用者管理生命周期。
 *       必须使用 mk_workqueue_deinit 清理。
 *       不会注册到全局 kobject 列表。
 *
 * 用法:
 *   static mk_workqueue_t my_wq;
 *   mk_workqueue_init(&my_wq, "my", 2, 1024);
 *   // ... 使用 ...
 *   mk_workqueue_deinit(&my_wq);
 */
int mk_workqueue_init(mk_workqueue_t *wq, const char *name, int worker_prio, size_t stack_size);

/**
 * @brief 反初始化静态工作队列
 *
 * 取消所有待处理和延迟的工作项，终止 worker 线程。
 * 不会释放 wq 结构体本身（由调用者管理）。
 *
 * @param wq 要反初始化的静态工作队列
 */
void mk_workqueue_deinit(mk_workqueue_t *wq);

/* ================================================================
 * 提交工作（线程上下文）
 * ================================================================ */

/**
 * @brief 提交工作项立即执行（线程上下文）
 *
 * 将工作项按优先级降序插入 pending_list，唤醒 worker 线程。
 * 若 worker 优先级高于当前线程，可能立即发生上下文切换。
 *
 * @param wq    目标工作队列
 * @param work  已初始化的工作项（状态必须为 MK_WORK_STATE_IDLE）
 * @return 0 成功，-EBUSY 工作已被提交，-EIDRM 工作队列已销毁
 *
 * @note 工作函数在 worker 线程上下文中执行（开中断环境）。
 */
int mk_schedule_work(mk_workqueue_t *wq, mk_work_item_t *work);

/**
 * @brief 提交延迟工作项（线程上下文，tick 延迟）
 *
 * @param wq          目标工作队列
 * @param work        已初始化的工作项
 * @param delay_ticks 延迟的系统 tick 数
 * @return 0 成功，-EBUSY 工作已被提交，-EIDRM 工作队列已销毁
 */
int mk_schedule_delayed_work(mk_workqueue_t *wq, mk_work_item_t *work, umword_t delay_ticks);

/**
 * @brief 提交延迟工作项（线程上下文，纳秒延迟）
 *
 * @param wq        目标工作队列
 * @param work      已初始化的工作项
 * @param delay_ns  延迟的纳秒数
 * @return 0 成功，-EBUSY 工作已被提交，-EIDRM 工作队列已销毁
 */
int mk_schedule_delayed_work_ns(mk_workqueue_t *wq, mk_work_item_t *work, uint64_t delay_ns);

/* ================================================================
 * 提交工作（ISR 上下文）
 * ================================================================ */

/**
 * @brief 提交工作项立即执行（ISR 上下文）
 *
 * 与 mk_schedule_work 功能相同，但使用 mk_thread_schedule_defer()
 * 延迟调度，安全在 ISR 中调用。
 *
 * @param wq    目标工作队列
 * @param work  已初始化的工作项
 * @return 0 成功，-EBUSY 工作已被提交，-EIDRM 工作队列已销毁
 */
int mk_schedule_work_from_isr(mk_workqueue_t *wq, mk_work_item_t *work);

/**
 * @brief 提交延迟工作项（ISR 上下文，tick 延迟）
 *
 * @param wq          目标工作队列
 * @param work        已初始化的工作项
 * @param delay_ticks 延迟的系统 tick 数
 * @return 0 成功，-EBUSY 工作已被提交，-EIDRM 工作队列已销毁
 */
int mk_schedule_delayed_work_from_isr(mk_workqueue_t *wq, mk_work_item_t *work, umword_t delay_ticks);

/**
 * @brief 提交延迟工作项（ISR 上下文，纳秒延迟）
 *
 * @param wq        目标工作队列
 * @param work      已初始化的工作项
 * @param delay_ns  延迟的纳秒数
 * @return 0 成功，-EBUSY 工作已被提交，-EIDRM 工作队列已销毁
 */
int mk_schedule_delayed_work_from_isr_ns(mk_workqueue_t *wq, mk_work_item_t *work, uint64_t delay_ns);

/* ================================================================
 * 取消 / 等待
 * ================================================================ */

/**
 * @brief 取消待处理或延迟的工作项
 *
 * - WORK_STATE_PENDING: 从 pending_list 中移除，状态恢复为 IDLE
 * - WORK_STATE_DELAYED: 停止定时器，从 delayed_list 移除，状态恢复为 IDLE
 * - MK_WORK_STATE_RUNNING: 无法取消，返回 -EBUSY
 *   （回调正在 worker 线程中执行，无法安全中断。若需要取消，
 *   应在回调内通过共享标志自行提前返回，或使用 mk_cancel_work 在
 *   下一次调度前阻止。）
 * - MK_WORK_STATE_IDLE/CANCELLED: 返回 -EALREADY
 *
 * @param work 要取消的工作项
 * @return 0 成功取消，-EBUSY 正在运行中无法取消，-EALREADY 已经空闲/已取消
 *
 * @note 取消成功后，complete_seq 会递增以通知 flush 等待者。
 *       取消后的工作项可重新提交。
 */
int mk_cancel_work(mk_work_item_t *work);

/**
 * @brief 等待所有当前已提交的工作项完成（溢出安全）
 *
 * 阻塞调用线程，直到所有在本次调用之前提交的工作项
 * （包括延迟工作）都已完成执行或被取消。
 *
 * @param wq 目标工作队列
 *
 * @note 本次调用之后提交的工作项不在等待范围内。
 *       可在任何线程上下文中调用。
 *       若 wq 无待处理工作，立即返回。
 *       使用溢出安全比较，正确处理 32 位序列号回绕。
 */
void mk_flush_workqueue(mk_workqueue_t *wq);
