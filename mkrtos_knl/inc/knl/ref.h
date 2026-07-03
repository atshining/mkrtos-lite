#pragma once

#include <cpulock.h>
#include <types.h>
#include <atomics.h>
typedef struct mk_ref_counter
{
    mk_atomic_t val;
} mk_ref_counter_t;

static inline void mk_ref_counter_init(mk_ref_counter_t *ref)
{
    mk_atomic_set(&ref->val, 0);
}
static inline void mk_ref_counter_inc(mk_ref_counter_t *ref)
{
    mk_atomic_inc(&ref->val);
}
static inline int mk_ref_counter_dec(mk_ref_counter_t *ref)
{
    return (int)mk_atomic_dec_return_old(&ref->val);
}
static inline int mk_ref_counter_val(mk_ref_counter_t *ref)
{
    return mk_atomic_read(&ref->val);
}

