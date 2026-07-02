/**
 * @file thread.h
 * @brief 用户态线程创建/退出系统调用封装
 *
 * 提供用户态可用线程操作接口，遵循 sync.h 的 static inline + errno 转换模式。
 * 线程栈由调用者预分配，最小 256 字节，需 8 字节对齐。
 */

#pragma once

#include <syscall.h>
#include <errno.h>
#include <stddef.h>

/**
 * @brief 创建用户态线程
 *
 * 在当前 task 中创建一个新线程，共享 task 的用户 RAM。
 *
 * @param entry      线程入口函数 void (*)(void *arg)
 * @param stack      预分配的栈底指针 (低地址，需 8 字节对齐)
 * @param stack_size 栈大小 (字节，最小 256)
 * @param arg        传递给入口函数的参数
 * @return >=0 tid，-1 失败并设置 errno (EINVAL/ENOMEM/ENOTSUP)
 */
static inline int thread_create(void (*entry)(void *), void *stack,
                                size_t stack_size, void *arg)
{
    long r = __syscall4(SYS_thread_create, (long)entry, (long)stack,
                        (long)stack_size, (long)arg);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 退出当前线程 (永不返回)
 *
 * 调用后当前线程进入僵尸队列，由 idle 线程回收资源。
 * 若为主线程 (usp_bottom != NULL)，将异常唤醒 task 中
 * 所有阻塞线程 (→ -ECANCELED)，通知 task 即将关闭。
 *
 * @note 线程退出前应释放所有持有的 mutex。
 *       若未释放，kernel 在 zombie 回收时走异常唤醒路径
 *       自动清理，但等待者会收到 -ECANCELED 而非正常获取锁。
 */
static inline void thread_exit(void)
{
    __syscall(SYS_thread_exit, 0, 0, 0);
    /* never returns */
    while (1) ;
}

/**
 * @brief 终止整个进程 (POSIX _exit)
 *
 * 从任意线程调用均终止当前 task 中的所有线程并回收进程资源。
 * 与 thread_exit() 的区别：
 *   - thread_exit() 仅在主线程调用时清理 task
 *   - _exit()   从任意线程调用均清理整个 task
 *
 * @param status  退出状态码（当前未使用，保留给 waitpid）
 */
static inline void _exit(int status)
{
    __syscall(SYS_exit, status, 0, 0);
    /* never returns */
    while (1) ;
}
