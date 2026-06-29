#pragma once
#include "types.h"

umword_t mk_cpulock_lock(void);
umword_t mk_cpulock_get_status(void);
void mk_cpulock_set(umword_t s);