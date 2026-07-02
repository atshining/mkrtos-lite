#pragma once
#include <types.h>
#include <util.h>

umword_t mk_cpulock_lock(void);
umword_t mk_cpulock_get_status(void);
void mk_cpulock_set(umword_t s);

/* ================================================================
 * cpulock 嵌套深度调试（CONFIG_DEBUG）
 *
 * 在 DEBUG 构建中跟踪 lock/set 配对，检测以下问题：
 * - mk_cpulock_set 调用次数超过 mk_cpulock_lock（负嵌套）
 * - 关键操作完成后仍有未释放的 cpulock（嵌套泄漏）
 *
 * mk_cpulock_debug_check_clean() 在已知应无锁持有的安全点调用
 * （如 idle 线程入口、系统初始化完成点），断言嵌套计数归零。
 * ================================================================ */
#if IS_ENABLED(CONFIG_DEBUG)
void mk_cpulock_debug_check_clean(void);
#else
static inline void mk_cpulock_debug_check_clean(void) {}
#endif
