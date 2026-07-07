/**
 * @file pthread.c
 * @brief pthread 线程生命周期实现 + TLS 共享槽 + 惰性初始化基础设施
 *
 * 包含:
 *   - pthread_create / pthread_exit / pthread_join / pthread_detach
 *   - pthread_self / pthread_equal
 *   - TLS 共享槽 (__tls_header)
 *   - 惰性初始化锁基础设施
 *   - detached 线程回收链表
 */

#include <pthread.h>
#include <thread.h>
#include <sync.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "pthread_impl.h"
#include <pthread_arch.h>

/* ================================================================
 * TLS 共享槽 — 内核在上下文切换时写入当前线程的 pthread_ptr
 *
 * 必须位于 .data 段最前面 (.data.tls_header 段)，
 * 地址 = task.ram_base + data_offset。内核 PendSV 中写入 slot[1]。
 * ================================================================ */

tls_header_t __tls_header = { NULL, NULL };  /* BSS, syscall 方式访问 */

/* ================================================================
 * 线程表
 * ================================================================ */

pthread_internal_t *g_thread_table[PTHREAD_MAX_THREADS];

/* ================================================================
 * 惰性初始化基础设施
 * ================================================================ */

int g_init_mutex_handle = -1;  /* 非 static: pthread_once.c 需要引用 */

/* mutex_create_typed — 用户态 syscall 封装 (必须在使用前定义) */
static inline int mutex_create_typed(int type)
{
    long r = __syscall(SYS_mutex_create, type, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 确保全局初始化锁已创建, 并为当前线程 (通常是 main) 创建 pthread_internal_t
 *
 * 首次调用时: 1)创建全局递归锁 2)注册 TLS 槽 3)为主线程分配内部结构,
 * 使主线程支持 pthread_key/pthread_exit/cleanup 等全部功能.
 */
static int g_tls_slot_registered = 0;
static pthread_internal_t g_main_internal;

void __pthread_ensure_init(void)
{
    if (g_init_mutex_handle >= 0) return;

    /* 1. 创建全局递归锁 */
    {
        int h = mutex_create_typed(1 /*MUTEX_RECURSIVE*/);
        if (h >= 0)
            g_init_mutex_handle = h;
    }

    /* 2. 注册 TLS 共享槽 */
    if (!g_tls_slot_registered) {
        __syscall(SYS_tls_register_slot, (long)&__tls_header, 0, 0);
        g_tls_slot_registered = 1;
    }

    /* 3. 为主线程 (当前线程) 创建 pthread_internal_t */
    {
        pthread_internal_t *self = &g_main_internal;
        int tid = (int)__syscall(SYS_thread_self, 0, 0, 0);
        memset(self, 0, sizeof(*self));
        self->magic       = PTHREAD_INTERNAL_MAGIC;
        self->tid         = tid;
        self->detachstate = PTHREAD_CREATE_JOINABLE;
        self->cancel_state = PTHREAD_CANCEL_ENABLE;
        self->cancel_type  = PTHREAD_CANCEL_DEFERRED;
        /* 注: stack=NULL, 因为主线程栈由内核分配, 不需要 free */
        __syscall(SYS_tls_set_pthread, 0 /*self*/, (long)self, 0);
        if (tid >= 0 && tid < PTHREAD_MAX_THREADS)
            g_thread_table[tid] = self;
    }
}

/* 受全局锁保护的惰性初始化 — mutex */
int __mutex_lazy_init(pthread_mutex_t *m, int type)
{
    if (m->handle != -2) return 0;

    if (g_init_mutex_handle < 0) {
        m->handle = mutex_create_typed(type);
        m->type   = type;
        return (m->handle >= 0) ? 0 : -1;
    }

    mutex_lock(g_init_mutex_handle, WAIT_FOREVER);
    if (m->handle == -2) {
        m->handle = mutex_create_typed(type);
        m->type   = type;
    }
    mutex_unlock(g_init_mutex_handle);
    return (m->handle >= 0) ? 0 : -1;
}

/* 受全局锁保护的惰性初始化 — cond */
int __cond_lazy_init(pthread_cond_t *c)
{
    if (c->handle != -2) return 0;

    if (g_init_mutex_handle < 0) {
        c->handle = condvar_create();
        return (c->handle >= 0) ? 0 : -1;
    }

    mutex_lock(g_init_mutex_handle, WAIT_FOREVER);
    if (c->handle == -2)
        c->handle = condvar_create();
    mutex_unlock(g_init_mutex_handle);
    return (c->handle >= 0) ? 0 : -1;
}

/* 受全局锁保护的惰性初始化 — rwlock */
int __rwlock_lazy_init(pthread_rwlock_t *rw)
{
    if (rw->handle != -2) return 0;

    if (g_init_mutex_handle < 0) {
        rw->handle = rwlock_create();
        return (rw->handle >= 0) ? 0 : -1;
    }

    mutex_lock(g_init_mutex_handle, WAIT_FOREVER);
    if (rw->handle == -2)
        rw->handle = rwlock_create();
    mutex_unlock(g_init_mutex_handle);
    return (rw->handle >= 0) ? 0 : -1;
}

/* 受全局锁保护的惰性初始化 — 通用 handle (cleanup mutex 等) */
int __handle_lazy_init(volatile int *handle_ptr)
{
    if (*handle_ptr != -2) return 0;

    if (g_init_mutex_handle < 0) {
        *handle_ptr = mutex_create();
        return (*handle_ptr >= 0) ? 0 : -1;
    }

    mutex_lock(g_init_mutex_handle, WAIT_FOREVER);
    if (*handle_ptr == -2)
        *handle_ptr = mutex_create();
    mutex_unlock(g_init_mutex_handle);
    return (*handle_ptr >= 0) ? 0 : -1;
}

/* ================================================================
 * 零开销获取当前线程内部指针
 * ================================================================ */

pthread_internal_t *__pthread_self_internal(void)
{
    /* 快速路径: 读 TLS 共享槽 (零 syscall, 启用 #if 1 后生效) */
    void *tp = __tls_header.pthread_ptr;
    if (tp && (unsigned long)tp >= CONFIG_SYS_DATA_ADDR) {
        pthread_internal_t *p = (pthread_internal_t *)tp;
        if (p->magic == PTHREAD_INTERNAL_MAGIC)
            return p;
    }
    /* 慢路径: syscall 兜底 */
    long ptr = __syscall(SYS_tls_get_pthread, 0, 0, 0);
    if (ptr >= CONFIG_SYS_DATA_ADDR) {
        pthread_internal_t *p = (pthread_internal_t *)ptr;
        if (p->magic == PTHREAD_INTERNAL_MAGIC)
            return p;
    }
    return NULL;
}

/* ================================================================
 * detached 线程惰性清理链表
 * ================================================================ */

typedef struct cleanup_node {
    struct cleanup_node *next;
    pthread_internal_t  *p;
    int                  tid;
} cleanup_node_t;

static cleanup_node_t *g_cleanup_head = NULL;
static int g_cleanup_mutex = -2;

void __pthread_cleanup_list_add(pthread_internal_t *p)
{
    cleanup_node_t *node = malloc(sizeof(*node));
    if (!node) return;

    node->p   = p;
    node->tid = p->tid;
    node->next = NULL;

    __handle_lazy_init(&g_cleanup_mutex);
    mutex_lock(g_cleanup_mutex, WAIT_FOREVER);
    node->next = g_cleanup_head;
    g_cleanup_head = node;
    mutex_unlock(g_cleanup_mutex);
}

void __pthread_reap_detached(void)
{
    cleanup_node_t **pp;

    __handle_lazy_init(&g_cleanup_mutex);
    mutex_lock(g_cleanup_mutex, WAIT_FOREVER);

    pp = &g_cleanup_head;
    while (*pp) {
        cleanup_node_t *node = *pp;
        long r = __syscall(SYS_thread_join, node->tid, 0, 0);

        if (r == 0) {
            /* 线程已死 → 回收资源 (仅当未被 pthread_join 抢先释放) */
            pthread_internal_t *dead = node->p;
            int dtid = node->tid;
            if (dtid >= 0 && dtid < PTHREAD_MAX_THREADS && g_thread_table[dtid]) {
                if (dead->stack && dead->stack_owned)
                    free(dead->stack);
                g_thread_table[dtid] = NULL;
                if (dead != &g_main_internal)
                    free(dead);
            }
            *pp = node->next;
            free(node);
        } else {
            pp = &node->next;
        }
    }

    mutex_unlock(g_cleanup_mutex);
}

/* ================================================================
 * 线程生命周期
 * ================================================================ */

static void __pthread_trampoline(void *arg)
{
    pthread_internal_t *p = (pthread_internal_t *)arg;
    /* tid 在 pthread_create 返回前可能是 0, 此处用 syscall 补正确值 */
    p->tid = (int)__syscall(SYS_thread_self, 0, 0, 0);

    pthread_trampoline_arch_init();

    void *result = p->start(p->arg);
    pthread_exit(result);
}

int pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                   void *(*start_routine)(void *), void *arg)
{
    pthread_internal_t *p;
    void *stack;
    size_t ssize;
    int detach;
    int tid;

    if (!thread || !start_routine)
        return EINVAL;

    /* 惰性回收已死的 detached 线程 */
    __pthread_reap_detached();

    ssize = (attr && attr->stacksize >= PTHREAD_STACK_MIN)
            ? attr->stacksize : PTHREAD_STACK_MIN;

    /* user-provided stack or heap allocation.
     * 内核 thread_user_ef_set 在 stack+stack_size 处写 argc/argv,
     * 多分配 8 字节防止越界破坏堆元数据 */
    if (attr && attr->stackaddr) {
        stack = attr->stackaddr;
    } else {
        stack = malloc(((ssize + 8 + 7) & ~(size_t)7));
        if (!stack) return EAGAIN;
    }

    p = calloc(1, sizeof(*p));
    if (!p) {
        if (!(attr && attr->stackaddr)) free(stack);
        return EAGAIN;
    }
    p->stack = stack;
    p->stack_owned = (attr && attr->stackaddr) ? 0 : 1;

    detach = (attr) ? attr->detachstate : PTHREAD_CREATE_JOINABLE;

    /* 填充内部结构 */
    p->magic         = PTHREAD_INTERNAL_MAGIC;
    p->start         = start_routine;
    p->arg           = arg;
    p->stack         = stack;
    p->stack_size    = ssize;
    p->detachstate   = detach;
    p->cancel_state  = PTHREAD_CANCEL_ENABLE;
    p->cancel_type   = PTHREAD_CANCEL_DEFERRED;
    p->cleanup_stack = NULL;

    /* 创建内核线程 */
    tid = thread_create(__pthread_trampoline, stack, ssize, p);
    if (tid < 0) {
        free(stack);
        free(p);
        return EAGAIN;
    }

    p->tid = tid;

    /* 设置内核 TLS 指针 — 必须在 thread_run 前完成，
     * 确保首次调度时 schde_to() 可正确写入 TLS 共享槽 */
    __syscall(SYS_tls_set_pthread, tid, (long)p, 0);

    /* 注册到线程表 */
    if (tid < PTHREAD_MAX_THREADS)
        g_thread_table[tid] = p;

    /* 设置优先级（若指定） */
    if (attr && attr->sched_priority > 0) {
        __syscall(SYS_thread_set_prio, tid, attr->sched_priority, 0);
    }

    *thread = tid;
    return 0;
}

void pthread_exit(void *value_ptr)
{
    pthread_internal_t *self = __pthread_self_internal();

    if (!self) {
        /* 非 pthread 线程: 直接调 thread_exit */
        thread_exit();
        /* never returns */
        while (1) ;
    }

    self->exit_value = value_ptr;

    /* 执行 cleanup stack */
    {
        _pthread_cleanup_buffer *cb = self->cleanup_stack;
        while (cb) {
            cb->routine(cb->arg);
            cb = cb->prev;
        }
        self->cleanup_stack = NULL;
    }

    /* 调用 key destructor */
    extern void __pthread_key_cleanup(pthread_internal_t *p);
    __pthread_key_cleanup(self);

    /* detached 线程加入清理链表 */
    if (self->detachstate == PTHREAD_CREATE_DETACHED)
        __pthread_cleanup_list_add(self);

    thread_exit();
    /* never returns */
}

int pthread_join(pthread_t thread, void **value_ptr)
{
    pthread_internal_t *p;
    long r;

    if (thread < 0 || thread >= PTHREAD_MAX_THREADS)
        return ESRCH;

    p = g_thread_table[thread];
    if (!p)
        return ESRCH;

    /* 阻塞等待 (含取消点 — 返回 -ECANCELED 时检测取消)
     * timeout_ns = WAIT_FOREVER_NS = 0xFFFFFFFFFFFFFFFF */
    for (;;) {
        r = __syscall(SYS_thread_join, thread,
                      (long)0xFFFFFFFF, (long)0xFFFFFFFF);
        if (r == 0)
            break;  /* 成功 */

        if (r == -ECANCELED) {
            /* 取消点: 若 cancel 启用则执行 cleanup + pthread_exit */
            __pthread_testcancel_check();
            /* cancel 被禁用 → 继续等待 */
            continue;
        }

        /* 其他错误 */
        errno = (int)(-r);
        return errno;
    }

    /* 获取返回值（用户态内存，线程退出前已写入） */
    if (value_ptr)
        *value_ptr = p->exit_value;

    /* 回收资源 (用户提供的栈不 free) */
    if (p->stack && p->stack_owned)
        free(p->stack);
    g_thread_table[thread] = NULL;
    /* 主线程用静态 g_main_internal, 不 free */
    if (p != &g_main_internal)
        free(p);

    return 0;
}

int pthread_detach(pthread_t thread)
{
    long r = __syscall(SYS_thread_detach, thread, 0, 0);
    if (r < 0) {
        errno = (int)(-r);
        return errno;
    }
    return 0;
}

pthread_t pthread_self(void)
{
    pthread_internal_t *self = (pthread_internal_t *)__tls_header.pthread_ptr;
    if (self)
        return (pthread_t)self->tid;
    return (pthread_t)__syscall(SYS_thread_self, 0, 0, 0);
}

int pthread_equal(pthread_t t1, pthread_t t2)
{
    return t1 == t2;
}

/* ================================================================
 * cleanup push/pop 实现
 * ================================================================ */

void __pthread_cleanup_push(_pthread_cleanup_buffer *buf,
                            void (*routine)(void *), void *arg)
{
    pthread_internal_t *self = __pthread_self_internal();
    buf->routine = routine;
    buf->arg     = arg;
    buf->prev    = self->cleanup_stack;
    self->cleanup_stack = buf;
}

void __pthread_cleanup_pop(_pthread_cleanup_buffer *buf, int execute)
{
    pthread_internal_t *self = __pthread_self_internal();
    self->cleanup_stack = buf->prev;
    if (execute)
        buf->routine(buf->arg);
}
