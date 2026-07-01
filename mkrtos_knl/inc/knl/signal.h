/**
 * @file signal.h
 * @brief POSIX 信号机制 — 内核内部 API
 *
 * 提供信号递送（signal delivery）接口，在 syscall_entry() 的安全点被调用。
 * 信号递送时机：系统调用返回用户态之前。
 *
 * 信号是 per-task 的（sig_pending + sig_handlers[] 存在 mk_task_t），
 * 信号屏蔽字是 per-thread 的（sig_mask 存在 mk_thread_t）。
 */

#pragma once

#include <types.h>
#include <asm/thread_arch.h>

struct mk_thread;
typedef struct mk_thread mk_thread_t;

struct mk_task;
typedef struct mk_task mk_task_t;

/* ---- sigaction 结构体（内核与用户态共享）---- */

struct sigaction {
    void (*sa_handler)(int);   /* 信号处理函数 / SIG_DFL / SIG_IGN */
    int sa_flags;              /* 标志位 (SA_RESTART etc.) */
    void (*sa_restorer)(void); /* sigreturn 蹦床地址 */
};

/* sigprocmask how 参数 */
#define SIG_BLOCK   0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

/* ---- 内核 API ---- */

/**
 * @brief 向 task 发送信号，并唤醒不屏蔽此信号的线程
 *
 * 设置 sig_pending 位，遍历 task 的线程列表，
 * 对每个不屏蔽此信号的非空闲/非死亡线程调用 mk_thread_signal_wakeup()。
 *
 * @param task 目标 task
 * @param sig  信号号 (1-31)
 * @return 0 成功，-EINVAL 无效参数
 */
int signal_send(mk_task_t *task, int sig);

/**
 * @brief 检查并递送当前线程的待处理信号
 *
 * 在 syscall_entry() 的安全点调用。
 * 计算 pending = task->sig_pending & ~cur->sig_mask，
 * 若有 pending 且未在 handler 中，则递送最低位信号。
 *
 * @param cur   当前线程
 * @param task  当前线程所属 task
 * @param entry 当前 syscall 的 entry_frame_t（用于修改返回上下文）
 */
void signal_deliver_pending(mk_thread_t *cur, mk_task_t *task,
                            entry_frame_t *entry);
