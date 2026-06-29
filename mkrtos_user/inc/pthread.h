/**
 * @file pthread.h
 * @brief POSIX 线程库 — 用户态 pthread 实现
 *
 * 基于 mkrtos-lite 内核线程和同步原语，提供标准 pthread API。
 * 线程 TLS 通过内核维护的 .data.tls_header 共享槽实现，零 syscall 开销。
 *
 * 支持接口:
 *   - 线程管理: pthread_create/exit/join/detach/self/equal
 *   - 互斥锁:   pthread_mutex_init/destroy/lock/trylock/unlock
 *   - 条件变量: pthread_cond_init/destroy/wait/timedwait/signal/broadcast
 *   - 读写锁:   pthread_rwlock_init/destroy/rdlock/wrlock/unlock
 *   - 线程取消: pthread_cancel/setcancelstate/setcanceltype/testcancel
 *   - TLS Key:  pthread_key_create/delete/setspecific/getspecific
 *   - 一次性:   pthread_once
 *   - 屏障:     pthread_barrier_init/destroy/wait
 *   - 属性:     pthread_attr_init/destroy/setxx/getxx
 */

#pragma once

#include <stddef.h>
#include <time.h>
#include <syscall.h>
#include <errno.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================
 * 常量定义
 * ================================================================ */

#define PTHREAD_KEYS_MAX          16
#define PTHREAD_STACK_MIN          2048

#define PTHREAD_CREATE_JOINABLE    0
#define PTHREAD_CREATE_DETACHED    1

#define PTHREAD_CANCEL_ENABLE      0
#define PTHREAD_CANCEL_DISABLE     1
#define PTHREAD_CANCEL_DEFERRED    0
#define PTHREAD_CANCEL_ASYNCHRONOUS 1

#define PTHREAD_ONCE_INIT          { 0, 0 }
#define PTHREAD_MUTEX_INITIALIZER  { -2, 0 }
#define PTHREAD_COND_INITIALIZER   { -2 }
#define PTHREAD_RWLOCK_INITIALIZER { -2 }
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP { -2, 1 }

#define PTHREAD_BARRIER_SERIAL_THREAD (-1)

/* PTHREAD_CANCELED — 线程被取消时的退出值 */
#define PTHREAD_CANCELED ((void *)-1)

/* ================================================================
 * 类型定义
 * ================================================================ */

typedef int pthread_t;
typedef int pthread_key_t;

typedef struct {
    int handle;     /* 内核 mutex handle (-2 = 待惰性初始化) */
    int type;       /* 0=MUTEX_NORMAL, 1=MUTEX_RECURSIVE, 2=MUTEX_ERRORCHECK */
} pthread_mutex_t;

typedef struct {
    int type;
} pthread_mutexattr_t;

typedef struct {
    int handle;     /* 内核 condvar handle (-2 = 待惰性初始化) */
} pthread_cond_t;

typedef int pthread_condattr_t;

typedef struct {
    int handle;     /* 内核 rwlock handle (-2 = 待惰性初始化) */
} pthread_rwlock_t;

typedef int pthread_rwlockattr_t;

typedef struct {
    int    detachstate;
    size_t stacksize;
    void  *stackaddr;
    int    sched_priority;
} pthread_attr_t;

typedef struct {
    int state;      /* 0=INIT, 2=DONE */
    int reserved;
} pthread_once_t;

typedef struct {
    int count;
    int waiting;
    unsigned int generation;  /* 每轮递增, 解决复用竞态; unsigned 双倍范围防溢出 */
    pthread_mutex_t mutex;
    pthread_cond_t cond;
} pthread_barrier_t;

typedef struct _pthread_cleanup_buffer {
    void (*routine)(void *);
    void *arg;
    struct _pthread_cleanup_buffer *prev;
} _pthread_cleanup_buffer;

/* ================================================================
 * 线程管理
 * ================================================================ */

int pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                   void *(*start_routine)(void *), void *arg);
void pthread_exit(void *value_ptr);
int pthread_join(pthread_t thread, void **value_ptr);
int pthread_detach(pthread_t thread);
pthread_t pthread_self(void);
int pthread_equal(pthread_t t1, pthread_t t2);

/* ================================================================
 * 互斥锁
 * ================================================================ */

int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr);
int pthread_mutex_destroy(pthread_mutex_t *mutex);
int pthread_mutex_lock(pthread_mutex_t *mutex);
int pthread_mutex_trylock(pthread_mutex_t *mutex);
int pthread_mutex_unlock(pthread_mutex_t *mutex);

int pthread_mutexattr_init(pthread_mutexattr_t *attr);
int pthread_mutexattr_destroy(pthread_mutexattr_t *attr);
int pthread_mutexattr_settype(pthread_mutexattr_t *attr, int type);
int pthread_mutexattr_gettype(const pthread_mutexattr_t *attr, int *type);

/* ================================================================
 * 条件变量
 * ================================================================ */

int pthread_cond_init(pthread_cond_t *cond, const pthread_condattr_t *attr);
int pthread_cond_destroy(pthread_cond_t *cond);
int pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex);
int pthread_cond_timedwait(pthread_cond_t *cond, pthread_mutex_t *mutex,
                           const struct timespec *abstime);
int pthread_cond_signal(pthread_cond_t *cond);
int pthread_cond_broadcast(pthread_cond_t *cond);

/* ================================================================
 * 读写锁
 * ================================================================ */

int pthread_rwlock_init(pthread_rwlock_t *rwlock, const pthread_rwlockattr_t *attr);
int pthread_rwlock_destroy(pthread_rwlock_t *rwlock);
int pthread_rwlock_rdlock(pthread_rwlock_t *rwlock);
int pthread_rwlock_tryrdlock(pthread_rwlock_t *rwlock);
int pthread_rwlock_wrlock(pthread_rwlock_t *rwlock);
int pthread_rwlock_trywrlock(pthread_rwlock_t *rwlock);
int pthread_rwlock_unlock(pthread_rwlock_t *rwlock);

/* ================================================================
 * 线程取消
 * ================================================================ */

int pthread_cancel(pthread_t thread);
int pthread_setcancelstate(int state, int *oldstate);
int pthread_setcanceltype(int type, int *oldtype);
void pthread_testcancel(void);

/* Cleanup handlers */
void __pthread_cleanup_push(_pthread_cleanup_buffer *buf,
                            void (*routine)(void *), void *arg);
void __pthread_cleanup_pop(_pthread_cleanup_buffer *buf, int execute);

#define pthread_cleanup_push(routine, arg)                              \
    do {                                                                \
        _pthread_cleanup_buffer __cb;                                   \
        __pthread_cleanup_push(&__cb, (routine), (arg))

#define pthread_cleanup_pop(execute)                                    \
        __pthread_cleanup_pop(&__cb, (execute));                        \
    } while (0)

/* ================================================================
 * 线程本地存储 Key
 * ================================================================ */

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *));
int pthread_key_delete(pthread_key_t key);
int pthread_setspecific(pthread_key_t key, const void *value);
void *pthread_getspecific(pthread_key_t key);

/* ================================================================
 * 一次性初始化
 * ================================================================ */

int pthread_once(pthread_once_t *once_control, void (*init_routine)(void));

/* ================================================================
 * 屏障
 * ================================================================ */

int pthread_barrier_init(pthread_barrier_t *barrier,
                         const void *attr, unsigned count);
int pthread_barrier_destroy(pthread_barrier_t *barrier);
int pthread_barrier_wait(pthread_barrier_t *barrier);

/* ================================================================
 * 线程属性
 * ================================================================ */

int pthread_attr_init(pthread_attr_t *attr);
int pthread_attr_destroy(pthread_attr_t *attr);
int pthread_attr_setdetachstate(pthread_attr_t *attr, int detachstate);
int pthread_attr_getdetachstate(const pthread_attr_t *attr, int *detachstate);
int pthread_attr_setstacksize(pthread_attr_t *attr, size_t stacksize);
int pthread_attr_getstacksize(const pthread_attr_t *attr, size_t *stacksize);
int pthread_attr_setstackaddr(pthread_attr_t *attr, void *stackaddr);
int pthread_attr_getstackaddr(const pthread_attr_t *attr, void **stackaddr);

#ifdef __cplusplus
}
#endif
