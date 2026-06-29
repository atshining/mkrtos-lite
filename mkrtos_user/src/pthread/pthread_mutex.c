/**
 * @file pthread_mutex.c
 * @brief pthread 互斥锁 — 基于内核 mutex 的薄封装
 *
 * 支持:
 *   - 静态初始化 (PTHREAD_MUTEX_INITIALIZER)
 *   - 惰性初始化 (首次 lock 时自动创建)
 *   - NORMAL / RECURSIVE / ERRORCHECK 三种类型
 *   - 属性设置
 */

#include <pthread.h>
#include <sync.h>

/* 引用 pthread.c 中的惰性初始化函数 */
extern int __mutex_lazy_init(pthread_mutex_t *m, int type);

/* mutex_create_typed — 用户态 syscall 封装 */
static inline int mutex_create_typed(int type)
{
    long r = __syscall(SYS_mutex_create, type, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr)
{
    int type = (attr) ? attr->type : 0;  /* 0 = MUTEX_NORMAL */
    int h = mutex_create_typed(type);
    if (h < 0) return EAGAIN;
    mutex->handle = h;
    mutex->type   = type;
    return 0;
}

int pthread_mutex_destroy(pthread_mutex_t *mutex)
{
    if (mutex->handle == -2) { mutex->handle = -1; return 0; }
    if (mutex->handle < 0) return EINVAL;
    mutex_destroy(mutex->handle);
    mutex->handle = -1;
    return 0;
}

int pthread_mutex_lock(pthread_mutex_t *mutex)
{
    if (__mutex_lazy_init(mutex, mutex->type) < 0) return EAGAIN;
    return mutex_lock(mutex->handle, WAIT_FOREVER);
}

int pthread_mutex_trylock(pthread_mutex_t *mutex)
{
    if (__mutex_lazy_init(mutex, mutex->type) < 0) return EAGAIN;
    return mutex_trylock(mutex->handle);
}

int pthread_mutex_unlock(pthread_mutex_t *mutex)
{
    if (mutex->handle == -2) return EPERM;
    return mutex_unlock(mutex->handle);
}

/* ================================================================
 * 属性
 * ================================================================ */

int pthread_mutexattr_init(pthread_mutexattr_t *attr)
{
    attr->type = 0;  /* MUTEX_NORMAL */
    return 0;
}

int pthread_mutexattr_destroy(pthread_mutexattr_t *attr)
{
    (void)attr;
    return 0;
}

int pthread_mutexattr_settype(pthread_mutexattr_t *attr, int type)
{
    attr->type = type;
    return 0;
}

int pthread_mutexattr_gettype(const pthread_mutexattr_t *attr, int *type)
{
    *type = attr->type;
    return 0;
}
