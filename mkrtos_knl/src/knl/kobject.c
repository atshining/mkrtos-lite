#include <kobject.h>
#include <string.h>
#include <auto_call.h>

static slist_head_t kobj_list[KNL_OBJ_TYPE_MAX];

void kobject_list_init(void)
{
    for (size_t i = 0; i < KNL_OBJ_TYPE_MAX; i++)
    {
        slist_init(&kobj_list[i]);
    }
}
INIT_KOBJ(kobject_list_init);
void kobject_release_dec_and_check(kobject_t *kobj)
{
    if (ref_counter_dec(&kobj->inc) == 1)
    {
        if (kobj->release)
        {
            kobj->release(kobj);
        }
    }
}
void kobject_list_add(kobject_t *kobj)
{
    assert(kobj);
    ref_counter_inc(&kobj->inc);
    slist_add(&kobj_list[kobj->kobj_type], &kobj->node);
}
void kobject_list_remove(kobject_t *kobj)
{
    assert(kobj);
    assert(slist_in_list(&kobj->node));
    slist_del(&kobj->node);
    kobject_release_dec_and_check(kobj);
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
