/**
 * @file sync_name.c
 * @brief 全局命名同步对象注册表实现
 */

#include <sync_name.h>
#include <string.h>
#include <kmem.h>
#include <mutex.h>
#include <cpulock.h>
#include <err.h>
#include <auto_call.h>
#include <ref.h>

/* ================================================================
 * 全局状态
 * ================================================================ */

static mk_slist_head_t sync_name_list = SLIST_HEAD_INIT(sync_name_list);
static mk_mutex_t sync_name_lock;

/* ================================================================
 * 初始化
 * ================================================================ */

void mk_sync_name_registry_init(void)
{
    mk_mutex_init(&sync_name_lock);
    /* sync_name_list 通过 SLIST_HEAD_INIT 已初始化 */
}

static void _sync_name_init(void)
{
    mk_sync_name_registry_init();
}
MK_INIT_KOBJ(_sync_name_init);

/* ================================================================
 * 内部辅助
 * ================================================================ */

/**
 * @brief 在持锁状态下查找匹配的条目
 * @return 找到的条目，未找到返回 NULL
 */
static mk_sync_name_entry_t *sync_name_find_locked(const char *name,
                                                 enum mk_knl_obj_type type)
{
    mk_sync_name_entry_t *entry;

    mk_slist_foreach(entry, &sync_name_list, node)
    {
        if (entry->type == type && strncmp(entry->name, name, MK_SYNC_NAME_MAX_LEN) == 0)
            return entry;
    }
    return NULL;
}

/* ================================================================
 * 公开 API
 * ================================================================ */

int mk_sync_name_register(const char *name, mk_kobject_t *kobj, enum mk_knl_obj_type type)
{
    mk_sync_name_entry_t *entry;
    mword_t status;

    if (!name || !kobj)
        return -EINVAL;

    if (type <= MK_BASE_KOBJ_TYPE || type >= MK_KNL_OBJ_TYPE_MAX)
        return -EINVAL;

    mk_mutex_lock(&sync_name_lock);

    /* 检查同名同类型是否已存在 */
    if (sync_name_find_locked(name, type))
    {
        mk_mutex_unlock(&sync_name_lock);
        return -EEXIST;
    }

    entry = mk_kmem_alloc(sizeof(mk_sync_name_entry_t));
    if (!entry)
    {
        mk_mutex_unlock(&sync_name_lock);
        return -ENOMEM;
    }

    strncpy(entry->name, name, MK_SYNC_NAME_MAX_LEN - 1);
    entry->name[MK_SYNC_NAME_MAX_LEN - 1] = '\0';
    entry->kobj = kobj;
    entry->type = type;

    /* 名称条目持有 kobject 引用 */
    mk_kobject_ref_inc(kobj);

    status = mk_cpulock_lock();
    mk_slist_add_append(&sync_name_list, &entry->node);
    mk_cpulock_set(status);

    mk_mutex_unlock(&sync_name_lock);
    return 0;
}

int mk_sync_name_unregister(const char *name, enum mk_knl_obj_type type)
{
    mk_sync_name_entry_t *entry;
    mword_t status;

    if (!name)
        return -EINVAL;

    mk_mutex_lock(&sync_name_lock);

    entry = sync_name_find_locked(name, type);
    if (!entry)
    {
        mk_mutex_unlock(&sync_name_lock);
        return -ENOENT;
    }

    status = mk_cpulock_lock();
    mk_slist_del(&entry->node);
    mk_cpulock_set(status);

    mk_mutex_unlock(&sync_name_lock);

    /* 释放名称条目持有的引用 */
    mk_kobject_release_dec_and_check(entry->kobj);
    mk_kmem_free(entry);

    return 0;
}

mk_kobject_t *mk_sync_name_lookup(const char *name, enum mk_knl_obj_type type)
{
    mk_sync_name_entry_t *entry;
    mk_kobject_t *kobj = NULL;

    if (!name)
        return NULL;

    mk_mutex_lock(&sync_name_lock);

    entry = sync_name_find_locked(name, type);
    if (entry)
    {
        kobj = entry->kobj;
        mk_kobject_ref_inc(kobj); /* 调用者持有引用 */
    }

    mk_mutex_unlock(&sync_name_lock);
    return kobj;
}

void mk_sync_name_unregister_for_kobj(mk_kobject_t *kobj)
{
    mk_sync_name_entry_t *entry, *tmp;
    mword_t status;

    if (!kobj)
        return;

    mk_mutex_lock(&sync_name_lock);

    mk_slist_foreach_safe(entry, tmp, &sync_name_list, node)
    {
        if (entry->kobj == kobj)
        {
            status = mk_cpulock_lock();
            mk_slist_del(&entry->node);
            mk_cpulock_set(status);

            /* 释放名称条目持有的引用 */
            mk_kobject_release_dec_and_check(entry->kobj);
            mk_kmem_free(entry);
        }
    }

    mk_mutex_unlock(&sync_name_lock);
}

void mk_sync_name_foreach(mk_sync_name_foreach_cb cb, void *arg)
{
    mk_sync_name_entry_t *entry;

    if (!cb)
        return;

    mk_mutex_lock(&sync_name_lock);

    mk_slist_foreach(entry, &sync_name_list, node)
    {
        int ref_count = mk_ref_counter_val(&entry->kobj->inc);

        if (!cb(entry->name, entry->type, entry->kobj, ref_count, arg))
            break;
    }

    mk_mutex_unlock(&sync_name_lock);
}

bool_t mk_sync_name_is_empty(void)
{
    bool_t empty;

    mk_mutex_lock(&sync_name_lock);
    empty = mk_slist_is_empty(&sync_name_list);
    mk_mutex_unlock(&sync_name_lock);

    return empty;
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_sync_name_register);
MK_EXPORT_SYMBOL(mk_sync_name_lookup);
MK_EXPORT_SYMBOL(mk_sync_name_unregister);
MK_EXPORT_SYMBOL(mk_sync_name_unregister_for_kobj);
