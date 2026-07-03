#pragma once
#include <types.h>
typedef struct mk_atomic
{
    umword_t counter;
} mk_atomic_t;

#define MK_ATOMIC_INIT(i) ((mk_atomic_t){(i)})

#define mk_atomic_read(v) (*(volatile umword_t *)(&(v)->counter))
#define mk_atomic_set(v, i) (((v)->counter) = i)

bool_t mk_atomic_cmpxchg(umword_t *v, umword_t old, umword_t new);
void mk_atomic_and(umword_t *l, umword_t val);
umword_t atomic_and_return(umword_t *l, umword_t val);
void mk_atomic_or(umword_t *l, umword_t val);
umword_t mk_atomic_sub_return(umword_t i, mk_atomic_t *v);
umword_t mk_atomic_sub_return_old(umword_t i, mk_atomic_t *v);
umword_t mk_atomic_add_return(umword_t i, mk_atomic_t *v);
umword_t atomic_fetch_and(umword_t i, mk_atomic_t *v);
umword_t atomic_fetch_or(umword_t i, mk_atomic_t *v);

static inline void mk_atomic_add(umword_t i, mk_atomic_t *v)
{
    mk_atomic_add_return(i, v);
}
static inline void mk_atomic_sub(umword_t i, mk_atomic_t *v)
{
    mk_atomic_sub_return(i, v);
}
static inline void mk_atomic_inc(mk_atomic_t *v)
{
    mk_atomic_add_return(1, v);
}
static inline void mk_atomic_dec(mk_atomic_t *v)
{
    mk_atomic_sub_return(1, v);
}
static inline umword_t mk_atomic_inc_return(mk_atomic_t *v)
{
    return mk_atomic_add_return(1, v);
}
static inline umword_t mk_atomic_dec_return(mk_atomic_t *v)
{
    return mk_atomic_sub_return(1, v);
}

static inline umword_t mk_atomic_dec_return_old(mk_atomic_t *v)
{
    return mk_atomic_sub_return_old(1, v);
}

static inline umword_t atomic_add_and_test(umword_t i, mk_atomic_t *v)
{
    return mk_atomic_add_return(i, v) == 0;
}

static inline umword_t atomic_sub_and_test(umword_t i, mk_atomic_t *v)
{
    return mk_atomic_sub_return(i, v) == 0;
}
static inline umword_t atomic_inc_and_test(mk_atomic_t *v)
{
    return mk_atomic_inc_return(v) == 0;
}
static inline umword_t atomic_dec_and_test(mk_atomic_t *v)
{
    return mk_atomic_dec_return(v) == 0;
}
static inline umword_t atomic_add_negative(umword_t i, mk_atomic_t *v)
{
    return (umword_t)mk_atomic_add_return(i, v) < 0;
}
