/**
 * @file pthread_impl.h
 * @brief pthread 内部类型和共享函数声明
 *
 * 仅在 mkrtos_user/src/pthread/ 内部使用，不对外暴露。
 */

#pragma once

#include <pthread.h>
#include <stddef.h>

/* ================================================================
 * 每线程内部结构 (权威定义)
 * ================================================================ */

#define PTHREAD_INTERNAL_MAGIC 0x70746872  /* 'pthr' */

typedef struct pthread_internal {
    unsigned magic;              /* PTHREAD_INTERNAL_MAGIC */
    void  *(*start)(void *);
    void   *arg;
    void   *exit_value;
    void   *stack;
    size_t  stack_size;
    int     tid;
    int     detachstate;
    int     errno_val;
    void   *key_values[PTHREAD_KEYS_MAX];

    int     stack_owned;    /* 1=堆分配需要 free, 0=用户提供 */

    /* cancel */
    int     cancel_state;
    int     cancel_type;
    int     cancel_requested;
    struct _pthread_cleanup_buffer *cleanup_stack;
} pthread_internal_t;

/* 获取当前线程内部指针 (pthread.c 实现) */
pthread_internal_t *__pthread_self_internal(void);

/* ================================================================
 * 全局变量
 * ================================================================ */

/* TLS header 类型 */
typedef struct {
    void *tls_block;
    void *pthread_ptr;
} tls_header_t;

/* TLS 共享槽 — 内核 PendSV 中写入当前线程的 pthread_ptr */
extern tls_header_t __tls_header;

/* tid → pthread_internal_t 映射表 */
#define PTHREAD_MAX_THREADS 32
extern pthread_internal_t *g_thread_table[PTHREAD_MAX_THREADS];

/* 全局初始化锁 — pthread_once 复用 */
extern int  g_init_mutex_handle;
extern void __pthread_ensure_init(void);

/* ================================================================
 * 惰性初始化 (pthread.c 实现)
 * ================================================================ */

int __mutex_lazy_init(pthread_mutex_t *m, int type);
int __cond_lazy_init(pthread_cond_t *c);
int __rwlock_lazy_init(pthread_rwlock_t *rw);
int __handle_lazy_init(volatile int *handle_ptr);

/* ================================================================
 * detached 清理链表 (pthread.c 实现)
 * ================================================================ */

void __pthread_reap_detached(void);
void __pthread_cleanup_list_add(pthread_internal_t *p);

/* ================================================================
 * 取消检测 (pthread_cancel.c 实现)
 * ================================================================ */

void __pthread_testcancel_check(void);

/* ================================================================
 * key 清理 (pthread_key.c 实现)
 * ================================================================ */

void __pthread_key_cleanup(pthread_internal_t *p);
