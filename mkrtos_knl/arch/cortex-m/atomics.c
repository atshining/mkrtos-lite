
#include <types.h>
#include <atomics.h>
#include <cpulock.h>
bool_t mk_atomic_cmpxchg(umword_t *v, umword_t old, umword_t new)
{
    bool_t ret = FALSE;
    mword_t status = mk_cpulock_lock();
    if (*v == old) {
        *v = new;
        ret = TRUE;
    }
    mk_cpulock_set(status);
    return ret;
}
void mk_atomic_and(umword_t *l, umword_t val)
{
    mword_t status = mk_cpulock_lock();
    *l &= val;
    mk_cpulock_set(status);
}
umword_t atomic_and_return(umword_t *l, umword_t val)
{
    umword_t ret;
    mword_t status = mk_cpulock_lock();
    *l &= val;
    ret = !!(*l);
    mk_cpulock_set(status);
    return ret;
}
void mk_atomic_or(umword_t *l, umword_t val)
{
    mword_t status = mk_cpulock_lock();
    *l |= val;
    mk_cpulock_set(status);
}
umword_t mk_atomic_sub_return(umword_t i, mk_atomic_t *v)
{
    umword_t ret;
    mword_t status = mk_cpulock_lock();
    v->counter -= i;
    ret = (v->counter);
    mk_cpulock_set(status);
    return ret;
}
umword_t mk_atomic_sub_return_old(umword_t i, mk_atomic_t *v)
{
    umword_t ret;
    mword_t status = mk_cpulock_lock();
    ret = v->counter;
    v->counter -= i;
    mk_cpulock_set(status);
    return ret;
}

umword_t mk_atomic_add_return(umword_t i, mk_atomic_t *v)
{
    umword_t ret;
    mword_t status = mk_cpulock_lock();
    v->counter += i;
    ret = (v->counter);
    mk_cpulock_set(status);
    return ret;
}
umword_t atomic_fetch_and(umword_t i, mk_atomic_t *v)
{
    umword_t ret;
    mword_t status = mk_cpulock_lock();
    ret = (v->counter);
    v->counter &= i;
    mk_cpulock_set(status);
    return ret;
}
umword_t atomic_fetch_or(umword_t i, mk_atomic_t *v)
{
    umword_t ret;
    mword_t status = mk_cpulock_lock();
    ret = (v->counter);
    v->counter |= i;
    mk_cpulock_set(status);
    return ret;
}
