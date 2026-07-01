#pragma once

#include <assert.h>
#include <slist.h>
#include <spinlock.h>
#include <types.h>
#include <util.h>
#include <ref.h>

struct mk_kobject;
typedef struct mk_kobject mk_kobject_t;

typedef bool_t (*mk_kobj_release_t)(mk_kobject_t *kobj);

#define MK_KOBJ_NAME_SIZE 6

/**
 * @brief 对象的类型
 *
 */
enum mk_knl_obj_type
{
    MK_BASE_KOBJ_TYPE,
    MK_THREAD_KOBJ_TYPE,
    MK_TASK_KOBJ_TYPE,
    MK_MUTEX_KOBJ_TYPE,
    MK_SEMAPHORE_KOBJ_TYPE,
    MK_MESSAGE_QUEUE_KOBJ_TYPE,
    MK_WORKQUEUE_KOBJ_TYPE,
    MK_POSIX_TIMER_KOBJ_TYPE,
    MK_SHM_KOBJ_TYPE,
    MK_CONDVAR_KOBJ_TYPE,
    MK_RWLOCK_KOBJ_TYPE,
    MK_KNL_OBJ_TYPE_MAX,
};
/**
 * @brief 以下信息用于调试
 *
 */
typedef struct mk_kobj_dbg
{
    char name[MK_KOBJ_NAME_SIZE]; //!< 对象名字
} mk_kobj_dbg_t;

/**
 * @brief 内核对象
 *
 */
typedef struct mk_kobject
{
    mk_spinlock_t lock; //!< 锁对象
    mk_kobj_dbg_t dbg;  //!< 调试用对象
    mk_slist_head_t node;   //!< 链表节点，kobject_list使用
    mk_slist_head_t task_node; //!< 线程链表节点，进程使用
    mk_ref_counter_t inc;
    mk_ref_counter_t handle_refs; //!< task handle 引用计数（不含临时引用）
    mk_kobj_release_t release; //!< 释放函数
    enum mk_knl_obj_type kobj_type; //!< 当前对象类型
} mk_kobject_t;


static inline void mk_kobject_ref_inc(mk_kobject_t *kobj)
{
    mk_ref_counter_inc(&kobj->inc);
}
static inline void mk_kobject_handle_ref_inc(mk_kobject_t *kobj)
{
    mk_ref_counter_inc(&kobj->handle_refs);
}
static inline void mk_kobject_handle_ref_dec(mk_kobject_t *kobj)
{
    mk_ref_counter_dec(&kobj->handle_refs);
}
static inline int mk_kobject_handle_ref_val(mk_kobject_t *kobj)
{
    return mk_ref_counter_val(&kobj->handle_refs);
}
bool_t mk_kobject_release_dec_and_check(mk_kobject_t *kobj);

void mk_kobject_set_name(mk_kobject_t *kobj, const char *name);
char *mk_kobject_get_name(mk_kobject_t *kobj);
void mk_kobject_invalidate(mk_kobject_t *kobj);
static inline void mk_kobject_init(mk_kobject_t *kobj, enum mk_knl_obj_type type)
{
    mk_spinlock_init(&kobj->lock);
    mk_ref_counter_init(&kobj->inc);
    mk_ref_counter_init(&kobj->handle_refs);
    kobj->release = NULL;
    mk_slist_init(&kobj->node);
    mk_slist_init(&kobj->task_node);
    kobj->kobj_type = type;
    kobj->dbg.name[0] = '\0';
}

static inline mword_t mk_kobject_lock(mk_kobject_t *kobj)
{
    return mk_spinlock_lock(&kobj->lock);
}
static inline void mk_kobject_unlock(mk_kobject_t *kobj, mword_t status)
{
    mk_spinlock_set(&kobj->lock, status);
}


void mk_kobject_list_init(void);
void mk_kobject_list_add_unlock(mk_kobject_t *kobj);
void mk_kobject_list_add(mk_kobject_t *kobj);
bool_t mk_kobject_list_remove(mk_kobject_t *kobj);

/**
 * @brief 安全遍历指定类型的所有内核对象
 *
 * @param type 对象类型 (MK_THREAD_KOBJ_TYPE 等)
 * @param cb   回调函数，返回 FALSE 停止遍历
 * @param arg  透传给回调的用户参数
 *
 * @note 内部持有 kobj_list 互斥锁，回调在锁保护下执行。
 *       回调中不得休眠或获取其他可能导致死锁的锁。
 */
void mk_kobject_foreach(enum mk_knl_obj_type type,
                     bool_t (*cb)(mk_kobject_t *, void *), void *arg);
