/**
 * @file pthread_rwlock.c
 * @brief pthread 读写锁 — 基于内核 rwlock 的薄封装
 */

#include <pthread.h>
#include <sync.h>

extern int __rwlock_lazy_init(pthread_rwlock_t *rw);

int pthread_rwlock_init(pthread_rwlock_t *rwlock, const pthread_rwlockattr_t *attr)
{
    (void)attr;
    int h = rwlock_create();
    if (h < 0) return EAGAIN;
    rwlock->handle = h;
    return 0;
}

int pthread_rwlock_destroy(pthread_rwlock_t *rwlock)
{
    if (rwlock->handle == -2) { rwlock->handle = -1; return 0; }
    if (rwlock->handle < 0) return EINVAL;
    rwlock_destroy(rwlock->handle);
    rwlock->handle = -1;
    return 0;
}

int pthread_rwlock_rdlock(pthread_rwlock_t *rwlock)
{
    if (__rwlock_lazy_init(rwlock) < 0) return EAGAIN;
    return rwlock_read_lock(rwlock->handle, WAIT_FOREVER);
}

int pthread_rwlock_tryrdlock(pthread_rwlock_t *rwlock)
{
    if (__rwlock_lazy_init(rwlock) < 0) return EAGAIN;
    return rwlock_read_trylock(rwlock->handle);
}

int pthread_rwlock_wrlock(pthread_rwlock_t *rwlock)
{
    if (__rwlock_lazy_init(rwlock) < 0) return EAGAIN;
    return rwlock_write_lock(rwlock->handle, WAIT_FOREVER);
}

int pthread_rwlock_trywrlock(pthread_rwlock_t *rwlock)
{
    if (__rwlock_lazy_init(rwlock) < 0) return EAGAIN;
    return rwlock_write_trylock(rwlock->handle);
}

int pthread_rwlock_unlock(pthread_rwlock_t *rwlock)
{
    if (rwlock->handle == -2) return EPERM;
    /*
     * sync.h wrappers return -1+errno.  Try write unlock first;
     * fall back to read unlock only when errno==EPERM.
     */
    int r = rwlock_write_unlock(rwlock->handle);
    if (r == -1 && errno == EPERM)
        r = rwlock_read_unlock(rwlock->handle);
    return r;
}
