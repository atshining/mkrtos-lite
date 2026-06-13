
#include <types.h>
#include <scheduler.h>
#include <ref.h>
#include <arch.h>
#include <kmem.h>
#include <string.h>
#include <thread.h>
#include <task.h>
#include <scheduler.h>
#include <asm/thread_arch.h>
#include <task.h>

static void thread_release(kobject_t *kobj)
{
    thread_t *th = container_of(kobj, thread_t, kobj);

    if (th->k_stack)
    {
        kmem_free(th->k_stack);
    }
    kmem_free(th);
}
void thread_init(thread_t *th)
{
    kobject_init(&th->kobj, THREAD_KOBJ_TYPE);
    sched_init(&th->sche);
    th->magic = THREAD_MAGIC;
    th->status = THREAD_IDLE;
    th->kobj.release = thread_release;
}
thread_t *thread_create_without_stack(int prio)
{
    thread_t *th = kmem_alloc(sizeof(thread_t));
    if (!th)
    {
        printk("thread_create failed\n");
        return NULL;
    }
    th->status = THREAD_IDLE;
    thread_init(th);
    thread_set_prio(th, prio);
    kobject_list_add(&th->kobj);
    return th;
}
thread_t *thread_create(size_t stack_size, int prio)
{
    thread_t *th = thread_create_without_stack(prio);

    if (!th)
    {
        printk("thread_create failed\n");
        return NULL;
    }
    th->k_stack = kmem_alloc(stack_size);
    if (!th->k_stack)
    {
        printk("thread_create failed\n");
        kmem_free(th);
        return NULL;
    }
    th->k_stack_size = stack_size;
    return th;
}

void thread_run(thread_t *th)
{
    bool_t ret;
    mword_t status;

    if (th->status != THREAD_IDLE)
    {
        return;
    }
    status = cpulock_lock();
    ret = scheduler_add(&th->sche);
    if (ret)
    {
        scheduler_next();
        thread_sche_arch();
    }
    cpulock_set(status);
}
thread_t *thread_create_run(size_t stack_size, int prio,
                            void (*entry)(void *arg), void *arg)
{
    task_t *tk = task_get_current();
    thread_t *th = thread_create(stack_size, prio);
    if (!th)
    {
        return NULL;
    }
    task_attach_thread(tk, th);
    thread_knl_ef_set(th, entry, (umword_t)arg);
    thread_run(th);
    return th;
}
void thread_schedule(void)
{
    mword_t status;

    status = cpulock_lock();
    if (scheduler_next())
    {
        thread_sche_arch();
    }
    cpulock_set(status);
}
void thread_suspend(void)
{
    mword_t status;

    status = cpulock_lock();
    thread_set_state(thread_get_current(), THREAD_SUSPEND);
    scheduler_del(&thread_get_current()->sche);
    thread_schedule();
    cpulock_set(status);
}
thread_t *thread_get_current(void)
{
    scheduler_t *sc;

    sc = scheduler_get_current();

    return sc->cur_sche ? container_of(sc->cur_sche, thread_t, sche) : NULL;
}
