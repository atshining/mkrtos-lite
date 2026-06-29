#pragma once

#include "types.h"

typedef struct mk_spinlock
{
    umword_t val;
} mk_spinlock_t;

void mk_spinlock_init(mk_spinlock_t *lock);
void mk_spinlock_invalidate(mk_spinlock_t *lock);
bool_t mk_spinlock_is_invalidation(mk_spinlock_t *lock);
mword_t mk_spinlock_lock(mk_spinlock_t *lock);
mword_t mk_spinlock_try_lock(mk_spinlock_t *lock);
void mk_spinlock_set(mk_spinlock_t *lock, mword_t status);
mword_t mk_spinlock_status(mk_spinlock_t *lock);
