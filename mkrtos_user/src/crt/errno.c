/**
 * @file errno.c
 * @brief 用户态 errno — per-thread 存储
 *
 * pthread 线程: errno 存储在 pthread_internal_t.errno_val
 * 非 pthread 线程: 回退到全局 __global_errno
 */

#include <errno.h>
#include <stddef.h>
#include "pthread_impl.h"

static int __global_errno;

int *__errno_location(void)
{
    pthread_internal_t *self = __pthread_self_internal();
    if (self)
        return &self->errno_val;
    return &__global_errno;
}
