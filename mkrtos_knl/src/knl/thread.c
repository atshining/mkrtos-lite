
#pragma once

#include <types.h>
#include <scheduler.h>
#include <ref.h>
#include <arch.h>
#include <kmem.h>
#include <string.h>
#include <thread.h>
#include <task.h>

void thread_init(thread_t *th)
{
    kobject_init(&th->kobj, THREAD_KOBJ_TYPE);
    sched_init(&th->sche);
    th->magic = THREAD_MAGIC;
}
thread_t *thread_create(void)
{
    thread_t *th = kmem_alloc(sizeof(thread_t));
    if (th)
    {
        memset(th, 0, sizeof(thread_t));
        thread_init(th);
        kobject_list_add(&th->kobj);
    }
    return th;
}
void thread_destroy(thread_t *th)
{
    kobject_list_remove(&th->kobj);
    kmem_free(th);
}

thread_t *thread_create_attach(task_t *tk)
{
    thread_t *th = thread_create();
    if (th)
    {
        task_attach_thread(tk, th);
    }
    return th;
}


