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

static slist_head_t sync_name_list = SLIST_HEAD_INIT(sync_name_list);
static mutex_t sync_name_lock;

/* ================================================================
 * 初始化
 * ================================================================ */

void sync_name_registry_init(void)
{
    mutex_init(&sync_name_lock);
    /* sync_name_list 通过 SLIST_HEAD_INIT 已初始化 */
}

static void _sync_name_init(void)
{
    sync_name_registry_init();
}
INIT_KOBJ(_sync_name_init);

/* ================================================================
 * 内部辅助
 * ================================================================ */

/**
 * @brief 在持锁状态下查找匹配的条目
 * @return 找到的条目，未找到返回 NULL
 */
static sync_name_entry_t *sync_name_find_locked(const char *name,
                                                 enum knl_obj_type type)
{
    sync_name_entry_t *entry;

    slist_foreach(entry, &sync_name_list, node)
    {
        if (entry->type == type && strncmp(entry->name, name, SYNC_NAME_MAX_LEN) == 0)
            return entry;
    }
    return NULL;
}

/* ================================================================
 * 公开 API
 * ================================================================ */

int sync_name_register(const char *name, kobject_t *kobj, enum knl_obj_type type)
{
    sync_name_entry_t *entry;
    mword_t status;

    if (!name || !kobj)
        return -EINVAL;

    if (type <= BASE_KOBJ_TYPE || type >= KNL_OBJ_TYPE_MAX)
        return -EINVAL;

    mutex_lock(&sync_name_lock);

    /* 检查同名同类型是否已存在 */
    if (sync_name_find_locked(name, type))
    {
        mutex_unlock(&sync_name_lock);
        return -EEXIST;
    }

    entry = kmem_alloc(sizeof(sync_name_entry_t));
    if (!entry)
    {
        mutex_unlock(&sync_name_lock);
        return -ENOMEM;
    }

    strncpy(entry->name, name, SYNC_NAME_MAX_LEN - 1);
    entry->name[SYNC_NAME_MAX_LEN - 1] = '\0';
    entry->kobj = kobj;
    entry->type = type;

    /* 名称条目持有 kobject 引用 */
    kobject_ref_inc(kobj);

    status = cpulock_lock();
    slist_add_append(&sync_name_list, &entry->node);
    cpulock_set(status);

    mutex_unlock(&sync_name_lock);
    return 0;
}

int sync_name_unregister(const char *name, enum knl_obj_type type)
{
    sync_name_entry_t *entry;
    mword_t status;

    if (!name)
        return -EINVAL;

    mutex_lock(&sync_name_lock);

    entry = sync_name_find_locked(name, type);
    if (!entry)
    {
        mutex_unlock(&sync_name_lock);
        return -ENOENT;
    }

    status = cpulock_lock();
    slist_del(&entry->node);
    cpulock_set(status);

    mutex_unlock(&sync_name_lock);

    /* 释放名称条目持有的引用 */
    kobject_release_dec_and_check(entry->kobj);
    kmem_free(entry);

    return 0;
}

kobject_t *sync_name_lookup(const char *name, enum knl_obj_type type)
{
    sync_name_entry_t *entry;
    kobject_t *kobj = NULL;

    if (!name)
        return NULL;

    mutex_lock(&sync_name_lock);

    entry = sync_name_find_locked(name, type);
    if (entry)
    {
        kobj = entry->kobj;
        kobject_ref_inc(kobj); /* 调用者持有引用 */
    }

    mutex_unlock(&sync_name_lock);
    return kobj;
}

void sync_name_unregister_for_kobj(kobject_t *kobj)
{
    sync_name_entry_t *entry, *tmp;
    mword_t status;

    if (!kobj)
        return;

    mutex_lock(&sync_name_lock);

    slist_foreach_safe(entry, tmp, &sync_name_list, node)
    {
        if (entry->kobj == kobj)
        {
            status = cpulock_lock();
            slist_del(&entry->node);
            cpulock_set(status);

            /* 释放名称条目持有的引用 */
            kobject_release_dec_and_check(entry->kobj);
            kmem_free(entry);
        }
    }

    mutex_unlock(&sync_name_lock);
}

void sync_name_foreach(sync_name_foreach_cb cb, void *arg)
{
    sync_name_entry_t *entry;

    if (!cb)
        return;

    mutex_lock(&sync_name_lock);

    slist_foreach(entry, &sync_name_list, node)
    {
        int ref_count = ref_counter_val(&entry->kobj->inc);

        if (!cb(entry->name, entry->type, entry->kobj, ref_count, arg))
            break;
    }

    mutex_unlock(&sync_name_lock);
}

bool_t sync_name_is_empty(void)
{
    bool_t empty;

    mutex_lock(&sync_name_lock);
    empty = slist_is_empty(&sync_name_list);
    mutex_unlock(&sync_name_lock);

    return empty;
}
