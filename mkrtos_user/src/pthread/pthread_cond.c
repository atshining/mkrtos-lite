/**
 * @file pthread_cond.c
 * @brief pthread 条件变量 — 基于内核 condvar 的薄封装
 */

#include <pthread.h>
#include <sync.h>
#include <time.h>
#include "pthread_impl.h"

extern int __cond_lazy_init(pthread_cond_t *c);
extern int __mutex_lazy_init(pthread_mutex_t *m, int type);

int pthread_cond_init(pthread_cond_t *cond, const pthread_condattr_t *attr)
{
    (void)attr;
    int h = condvar_create();
    if (h < 0) return EAGAIN;
    cond->handle = h;
    return 0;
}

int pthread_cond_destroy(pthread_cond_t *cond)
{
    if (cond->handle == -2) { cond->handle = -1; return 0; }
    if (cond->handle < 0) return EINVAL;
    condvar_destroy(cond->handle);
    cond->handle = -1;
    return 0;
}

int pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex)
{
    int r;

    if (__cond_lazy_init(cond) < 0) return EAGAIN;
    if (__mutex_lazy_init(mutex, mutex->type) < 0) return EAGAIN;

    for (;;) {
        r = condvar_wait(cond->handle, mutex->handle, WAIT_FOREVER);
        if (r == 0) return 0;

        /* 取消点: 被 pthread_cancel 唤醒 */
        if (errno == ECANCELED) {
            __pthread_testcancel_check();
            /* cancel 被禁用 → re-acquire mutex 后继续等待 */
            continue;
        }

        return r;
    }
}

int pthread_cond_timedwait(pthread_cond_t *cond, pthread_mutex_t *mutex,
                           const struct timespec *abstime)
{
    uint64_t timeout_ns;
    int r;

    if (__cond_lazy_init(cond) < 0) return EAGAIN;
    if (__mutex_lazy_init(mutex, mutex->type) < 0) return EAGAIN;

    if (!abstime)
        return pthread_cond_wait(cond, mutex);

    timeout_ns = (uint64_t)abstime->tv_sec * 1000000000ULL
               + (uint64_t)abstime->tv_nsec;

    for (;;) {
        r = condvar_wait_ns(cond->handle, mutex->handle, timeout_ns);
        if (r == 0) return 0;

        /* 取消点 */
        if (errno == ECANCELED) {
            __pthread_testcancel_check();
            continue;
        }

        return r;
    }
}

int pthread_cond_signal(pthread_cond_t *cond)
{
    if (__cond_lazy_init(cond) < 0) return EAGAIN;
    return condvar_signal(cond->handle);
}

int pthread_cond_broadcast(pthread_cond_t *cond)
{
    if (__cond_lazy_init(cond) < 0) return EAGAIN;
    return condvar_broadcast(cond->handle);
}
