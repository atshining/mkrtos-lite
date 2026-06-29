/**
 * @file pthread_cancel.c
 * @brief pthread 线程取消 — cancel + 取消点检测
 *
 * 实现:
 *   - pthread_cancel: syscall + 用户态 flag 双写
 *   - __pthread_testcancel_check: 内部取消检测, 执行 cleanup + pthread_exit
 *   - pthread_testcancel: 显式取消点
 *   - setcancelstate / setcanceltype: 纯用户态
 *
 * 取消点集成: 阻塞操作 (pthread_join, pthread_cond_wait 等) 的 wrapper
 * 在 syscall 返回 -ECANCELED 时, 调用 __pthread_testcancel_check()。
 * 若 cancel 被禁用则忽略继续等待; 若启用则执行 cleanup stack +
 * key destructor 后 pthread_exit(PTHREAD_CANCELED)。
 */

#include <pthread.h>
#include <sync.h>
#include <thread.h>
#include <stdlib.h>
#include "pthread_impl.h"

/* 引用其他模块的函数 */
void __pthread_key_cleanup(pthread_internal_t *p);
void __pthread_cleanup_list_add(pthread_internal_t *p);

/**
 * @brief 内部取消检测 — 检查用户态 flag 并在需要时执行取消
 *
 * 由阻塞操作 wrapper 和 pthread_testcancel 调用。
 * 若 cancel 已请求且状态为 ENABLE, 执行 cleanup stack + key destructor,
 * 处理 detached 清理, 然后 pthread_exit(PTHREAD_CANCELED)。
 * 此函数在取消不满足条件时正常返回。
 */
void __pthread_testcancel_check(void)
{
    pthread_internal_t *self;
    _pthread_cleanup_buffer *cb;

    self = __pthread_self_internal();
    if (!self) return;

    /* 取消被禁用 — 忽略 */
    if (self->cancel_state != PTHREAD_CANCEL_ENABLE) return;

    /* 无取消请求 — 正常返回 */
    if (!self->cancel_requested) return;

    /* === 执行取消: cleanup stack (LIFO) === */
    cb = self->cleanup_stack;
    while (cb) {
        cb->routine(cb->arg);
        cb = cb->prev;
    }
    self->cleanup_stack = NULL;

    /* === 执行 key destructor === */
    __pthread_key_cleanup(self);

    /* === detached 线程加入清理链表 === */
    if (self->detachstate == PTHREAD_CREATE_DETACHED)
        __pthread_cleanup_list_add(self);

    /* === 以 PTHREAD_CANCELED 退出 (永不返回) === */
    self->exit_value = PTHREAD_CANCELED;
    thread_exit();
    /* never reaches here */
}

/* ================================================================
 * 公共 API
 * ================================================================ */

int pthread_setcancelstate(int state, int *oldstate)
{
    pthread_internal_t *self;

    if (state != PTHREAD_CANCEL_ENABLE && state != PTHREAD_CANCEL_DISABLE)
        return EINVAL;

    self = __pthread_self_internal();
    if (!self) return ESRCH;

    if (oldstate) *oldstate = self->cancel_state;
    self->cancel_state = state;
    return 0;
}

int pthread_setcanceltype(int type, int *oldtype)
{
    pthread_internal_t *self;

    if (type != PTHREAD_CANCEL_DEFERRED && type != PTHREAD_CANCEL_ASYNCHRONOUS)
        return EINVAL;

    self = __pthread_self_internal();
    if (!self) return ESRCH;

    if (oldtype) *oldtype = self->cancel_type;
    self->cancel_type = type;
    return 0;
}

int pthread_cancel(pthread_t thread)
{
    long r;

    /* 1. 先写用户态 flag — 防止目标线程在 force_wake 后、
     *    syscall 返回前错过取消检测 */
    if (thread >= 0 && thread < PTHREAD_MAX_THREADS) {
        pthread_internal_t *target = g_thread_table[thread];
        if (target)
            target->cancel_requested = 1;
    }

    /* 2. 内核侧: 设置 cancel_requested + force_wake */
    r = __syscall(SYS_thread_cancel, thread, 0, 0);
    if (r < 0) {
        errno = (int)(-r);
        return errno;
    }

    return 0;
}

void pthread_testcancel(void)
{
    __pthread_testcancel_check();
}
