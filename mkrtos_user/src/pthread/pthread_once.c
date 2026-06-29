/**
 * @file pthread_once.c
 * @brief pthread_once — 确保 init 函数仅执行一次
 *
 * 复用全局初始化锁 (g_init_mutex_handle)，无额外内存开销。
 */

#include <pthread.h>
#include <sync.h>
#include "pthread_impl.h"

extern int g_init_mutex_handle;

int pthread_once(pthread_once_t *once_control, void (*init_routine)(void))
{
    if (once_control->state == 2) return 0;

    if (g_init_mutex_handle < 0) {
        if (once_control->state == 0) {
            init_routine();
            once_control->state = 2;
        }
        return 0;
    }

    mutex_lock(g_init_mutex_handle, WAIT_FOREVER);
    if (once_control->state == 0) {
        init_routine();
        __asm__ volatile("dmb" ::: "memory");
        once_control->state = 2;
    }
    mutex_unlock(g_init_mutex_handle);
    return 0;
}
