#include <kobject.h>
#include <mutex.h>
#include <string.h>
#include <auto_call.h>

static slist_head_t kobj_list[KNL_OBJ_TYPE_MAX];
static mutex_t lock;

static void kobj_list_lock(void)
{
    mutex_lock(&lock);
}
static void kobj_list_unlock(void)
{
    mutex_unlock(&lock);
}
void kobject_list_init(void)
{
    static bool_t inited = FALSE;

    if (inited)
    {
        return;
    }
    inited = TRUE;

    for (size_t i = 0; i < KNL_OBJ_TYPE_MAX; i++)
    {
        slist_init(&kobj_list[i]);
    }
    mutex_init(&lock);
}
INIT_LOW_HARD(kobject_list_init);
bool_t kobject_release_dec_and_check(kobject_t *kobj)
{
    if (ref_counter_dec(&kobj->inc) == 1)
    {
        if (kobj->release)
        {
            return kobj->release(kobj);
        }
    }
    return FALSE;
}
void kobject_list_add_unlock(kobject_t *kobj)
{
    assert(kobj);

    ref_counter_inc(&kobj->inc);
    slist_add(&kobj_list[kobj->kobj_type], &kobj->node);
}
void kobject_list_add(kobject_t *kobj)
{
    assert(kobj);

    kobj_list_lock();
    kobject_list_add_unlock(kobj);
    kobj_list_unlock();
}
bool_t kobject_list_remove(kobject_t *kobj)
{
    assert(kobj);
    kobj_list_lock();
    slist_del(&kobj->node);
    kobj_list_unlock();
    return kobject_release_dec_and_check(kobj);
}

void kobject_set_name(kobject_t *kobj, const char *name)
{
    assert(kobj);
    strncpy(kobj->dbg.name, name, KOBJ_NAME_SIZE);
    kobj->dbg.name[KOBJ_NAME_SIZE - 1] = 0;
}

char *kobject_get_name(kobject_t *kobj)
{
    return kobj->dbg.name;
}

void kobject_invalidate(kobject_t *kobj)
{
    assert(!spinlock_is_invalidation(&kobj->lock));
    spinlock_invalidate(&kobj->lock);
}

void kobject_foreach(enum knl_obj_type type,
                     bool_t (*cb)(kobject_t *, void *), void *arg)
{
    kobject_t *kobj;

    assert(type < KNL_OBJ_TYPE_MAX);

    kobj_list_lock();
    slist_foreach(kobj, &kobj_list[type], node)
    {
        if (!cb(kobj, arg))
            break;
    }
    kobj_list_unlock();
}
