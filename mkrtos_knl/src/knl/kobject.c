#include <kobject.h>
#include <mutex.h>
#include <string.h>
#include <auto_call.h>

static mk_slist_head_t kobj_list[MK_KNL_OBJ_TYPE_MAX];
static mk_mutex_t lock;

static void kobj_list_lock(void)
{
    mk_mutex_lock(&lock);
}
static void kobj_list_unlock(void)
{
    mk_mutex_unlock(&lock);
}
void mk_kobject_list_init(void)
{
    static bool_t inited = FALSE;

    if (inited)
    {
        return;
    }
    inited = TRUE;

    for (size_t i = 0; i < MK_KNL_OBJ_TYPE_MAX; i++)
    {
        mk_slist_init(&kobj_list[i]);
    }
    mk_mutex_init(&lock);
}
MK_INIT_LOW_HARD(mk_kobject_list_init);
bool_t mk_kobject_release_dec_and_check(mk_kobject_t *kobj)
{
    if (mk_ref_counter_dec(&kobj->inc) == 1)
    {
        if (kobj->release)
        {
            return kobj->release(kobj);
        }
    }
    return FALSE;
}
void mk_kobject_list_add_unlock(mk_kobject_t *kobj)
{
    assert(kobj);

    mk_ref_counter_inc(&kobj->inc);
    mk_slist_add(&kobj_list[kobj->kobj_type], &kobj->node);
}
void mk_kobject_list_add(mk_kobject_t *kobj)
{
    assert(kobj);

    kobj_list_lock();
    mk_kobject_list_add_unlock(kobj);
    kobj_list_unlock();
}
bool_t mk_kobject_list_remove(mk_kobject_t *kobj)
{
    assert(kobj);
    kobj_list_lock();
    mk_slist_del(&kobj->node);
    kobj_list_unlock();
    return mk_kobject_release_dec_and_check(kobj);
}

void mk_kobject_set_name(mk_kobject_t *kobj, const char *name)
{
    assert(kobj);
    strncpy(kobj->dbg.name, name, MK_KOBJ_NAME_SIZE);
    kobj->dbg.name[MK_KOBJ_NAME_SIZE - 1] = 0;
}

char *mk_kobject_get_name(mk_kobject_t *kobj)
{
    return kobj->dbg.name;
}

void mk_kobject_invalidate(mk_kobject_t *kobj)
{
    assert(!mk_spinlock_is_invalidation(&kobj->lock));
    mk_spinlock_invalidate(&kobj->lock);
}

void mk_kobject_foreach(enum mk_knl_obj_type type,
                     bool_t (*cb)(mk_kobject_t *, void *), void *arg)
{
    mk_kobject_t *kobj;

    assert(type < MK_KNL_OBJ_TYPE_MAX);

    kobj_list_lock();
    mk_slist_foreach(kobj, &kobj_list[type], node)
    {
        if (!cb(kobj, arg))
            break;
    }
    kobj_list_unlock();
}
