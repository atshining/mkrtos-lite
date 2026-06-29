/**
 * @file pthread_key.c
 * @brief pthread 线程本地存储 Key
 *
 * 键值存储在 pthread_internal_t.key_values[] 中，每个线程独立。
 * 键表是全局的，受互斥锁保护。
 */

#include <pthread.h>
#include <sync.h>
#include <stdlib.h>
#include <string.h>
#include "pthread_impl.h"

/* 内部结构 */
typedef struct {
    int   in_use;
    void (*destructor)(void *);
} key_desc_t;

static key_desc_t g_key_table[PTHREAD_KEYS_MAX];
static int g_key_mutex = -2;

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *))
{
    int i;

    if (!key) return EINVAL;

    __handle_lazy_init(&g_key_mutex);
    mutex_lock(g_key_mutex, WAIT_FOREVER);

    for (i = 0; i < PTHREAD_KEYS_MAX; i++) {
        if (!g_key_table[i].in_use) {
            g_key_table[i].in_use      = 1;
            g_key_table[i].destructor  = destructor;
            mutex_unlock(g_key_mutex);
            *key = i;
            return 0;
        }
    }

    mutex_unlock(g_key_mutex);
    return EAGAIN;
}

int pthread_key_delete(pthread_key_t key)
{
    if (key < 0 || key >= PTHREAD_KEYS_MAX) return EINVAL;

    __handle_lazy_init(&g_key_mutex);
    mutex_lock(g_key_mutex, WAIT_FOREVER);
    g_key_table[key].in_use     = 0;
    g_key_table[key].destructor = NULL;
    mutex_unlock(g_key_mutex);
    return 0;
}

int pthread_setspecific(pthread_key_t key, const void *value)
{
    pthread_internal_t *self;

    if (key < 0 || key >= PTHREAD_KEYS_MAX) return EINVAL;
    if (!g_key_table[key].in_use) return EINVAL;

    self = __pthread_self_internal();
    if (!self) return ESRCH;

    self->key_values[key] = (void *)value;
    return 0;
}

void *pthread_getspecific(pthread_key_t key)
{
    pthread_internal_t *self;

    if (key < 0 || key >= PTHREAD_KEYS_MAX) return NULL;
    if (!g_key_table[key].in_use) return NULL;

    self = __pthread_self_internal();
    if (!self) return NULL;

    return self->key_values[key];
}

/**
 * @brief 线程退出时调用，执行所有 key 的 destructor
 */
void __pthread_key_cleanup(pthread_internal_t *p)
{
    int i;

    for (i = 0; i < PTHREAD_KEYS_MAX; i++) {
        if (g_key_table[i].in_use && g_key_table[i].destructor) {
            void *val = p->key_values[i];
            if (val) {
                p->key_values[i] = NULL;
                g_key_table[i].destructor(val);
            }
        }
    }
}
