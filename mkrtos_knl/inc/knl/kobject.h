#pragma once

#include <assert.h>
#include <slist.h>
#include <spinlock.h>
#include <types.h>
#include <util.h>
#include <ref.h>

struct kobject;
typedef struct kobject kobject_t;

typedef bool_t (*kobj_release_t)(kobject_t *kobj);

#define KOBJ_NAME_SIZE 6

/**
 * @brief 对象的类型
 *
 */
enum knl_obj_type
{
    BASE_KOBJ_TYPE,
    THREAD_KOBJ_TYPE,
    TASK_KOBJ_TYPE,
    MUTEX_KOBJ_TYPE,
    SEMAPHORE_KOBJ_TYPE,
    MESSAGE_QUEUE_KOBJ_TYPE,
    WORKQUEUE_KOBJ_TYPE,
    POSIX_TIMER_KOBJ_TYPE,
    SHM_KOBJ_TYPE,
    CONDVAR_KOBJ_TYPE,
    RWLOCK_KOBJ_TYPE,
    KNL_OBJ_TYPE_MAX,
};
/**
 * @brief 以下信息用于调试
 *
 */
typedef struct kobj_dbg
{
    char name[KOBJ_NAME_SIZE]; //!< 对象名字
} kobj_dbg_t;

/**
 * @brief 内核对象
 *
 */
typedef struct kobject
{
    spinlock_t lock; //!< 锁对象
    kobj_dbg_t dbg;  //!< 调试用对象
    slist_head_t node;   //!< 链表节点，kobject_list使用
    slist_head_t task_node; //!< 线程链表节点，进程使用
    ref_counter_t inc;
    kobj_release_t release; //!< 释放函数
    enum knl_obj_type kobj_type; //!< 当前对象类型
} kobject_t;


static inline void kobject_ref_inc(kobject_t *kobj)
{
    ref_counter_inc(&kobj->inc);
}
bool_t kobject_release_dec_and_check(kobject_t *kobj);

void kobject_set_name(kobject_t *kobj, const char *name);
char *kobject_get_name(kobject_t *kobj);
void kobject_invalidate(kobject_t *kobj);
static inline void kobject_init(kobject_t *kobj, enum knl_obj_type type)
{
    spinlock_init(&kobj->lock);
    ref_counter_init(&kobj->inc);
    kobj->release = NULL;
    slist_init(&kobj->node);
    slist_init(&kobj->task_node);
    kobj->kobj_type = type;
    kobj->dbg.name[0] = '\0';
}

static inline mword_t kobject_lock(kobject_t *kobj)
{
    return spinlock_lock(&kobj->lock);
}
static inline void kobject_unlock(kobject_t *kobj, mword_t status)
{
    spinlock_set(&kobj->lock, status);
}


void kobject_list_init(void);
void kobject_list_add_unlock(kobject_t *kobj);
void kobject_list_add(kobject_t *kobj);
bool_t kobject_list_remove(kobject_t *kobj);

/**
 * @brief 安全遍历指定类型的所有内核对象
 *
 * @param type 对象类型 (THREAD_KOBJ_TYPE 等)
 * @param cb   回调函数，返回 FALSE 停止遍历
 * @param arg  透传给回调的用户参数
 *
 * @note 内部持有 kobj_list 互斥锁，回调在锁保护下执行。
 *       回调中不得休眠或获取其他可能导致死锁的锁。
 */
void kobject_foreach(enum knl_obj_type type,
                     bool_t (*cb)(kobject_t *, void *), void *arg);
