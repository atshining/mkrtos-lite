/**
 * @file cpulock.c
 * @author ATShining (1358745329@qq.com)
 * @brief CPU 锁实现 — 基于 PRIMASK 的中断禁用/恢复
 * @version 0.2
 * @date 2023-09-29
 *
 * @copyright Copyright (c) 2023
 *
 * mk_cpulock_lock / mk_cpulock_set 成对使用：
 *   umword_t s = mk_cpulock_lock();   // 禁用中断，保存状态
 *   ... 临界区操作 ...
 *   mk_cpulock_set(s);                // 恢复到锁之前的中断状态
 *
 * 注意：这不是递归锁。在 DEBUG 构建中增加了嵌套计数追踪，
 * 用于检测 lock/set 失配问题。
 */
#include "types.h"
#include "arch.h"
#include "cpulock.h"
#include "assert.h"
#include "printk.h"

#if IS_ENABLED(CONFIG_DEBUG)
/* ================================================================
 * DEBUG: 嵌套深度追踪
 *
 * g_cpulock_nesting 记录当前未配对的 lock 调用次数。
 * mk_cpulock_lock 递增，mk_cpulock_set 递减。
 * 若 g_cpulock_nesting < 0，说明 set 多于 lock（软件 bug）。
 * ================================================================ */
static volatile int g_cpulock_nesting = 0;
#endif

/**
 * @brief 锁住当前 CPU — 禁用中断并返回之前的状态
 *
 * @return umword_t 调用前的 PRIMASK 值（0=中断使能，1=中断禁用）
 */
umword_t mk_cpulock_lock(void)
{
    umword_t res;

    res = intr_status();
    cli();

#if IS_ENABLED(CONFIG_DEBUG)
    g_cpulock_nesting++;
#endif

    return res;
}

/**
 * @brief 获取 CPU 锁的当前状态
 *
 * @return umword_t 当前 PRIMASK 值（非零=中断禁用/锁已持有）
 */
umword_t mk_cpulock_get_status(void)
{
    umword_t res;

    res = intr_status();
    return res;
}

/**
 * @brief 恢复 CPU 锁到指定状态
 *
 * @param s mk_cpulock_lock 返回的状态值。
 *          非零 → 禁用中断（cli）
 *          零   → 使能中断（sti）
 *
 * @note 必须与 mk_cpulock_lock 配对调用，传入对应的返回值。
 *       DEBUG 构建中会检查嵌套计数防止 set 多于 lock。
 */
void mk_cpulock_set(umword_t s)
{
#if IS_ENABLED(CONFIG_DEBUG)
    /*
     * 防御：若 set 调用多于 lock，嵌套计数已为负。
     * 在调用 cli/sti 之前捕获此 bug，避免掩盖根因。
     */
    if (g_cpulock_nesting <= 0)
    {
        mk_printk("\n[FATAL] %s:%d: cpulock underflow! nesting=%d, "
                  "mk_cpulock_set called without matching mk_cpulock_lock\n",
                  __FILE__, __LINE__, g_cpulock_nesting);
        assert(0 && "cpulock_set underflow");
    }
    g_cpulock_nesting--;
#endif

    if (s)
    {
        cli();
    }
    else
    {
        sti();
    }
}

#if IS_ENABLED(CONFIG_DEBUG)
/**
 * @brief 检查 cpulock 嵌套计数是否归零
 *
 * 在已知应无锁持有的安全点调用（如 idle 线程入口、系统初始化后），
 * 断言所有 lock 都已正确配对 set。
 *
 * 若检测到泄漏（g_cpulock_nesting > 0），打印 FATA L错误并触发 assert
 * 以便 JTAG 调试定位未释放 cpulock 的代码路径。
 */
void mk_cpulock_debug_check_clean(void)
{
    if (g_cpulock_nesting != 0)
    {
        mk_printk("\n[FATAL] %s:%d: cpulock nesting leak detected! "
                  "nesting=%d (expected 0)\n",
                  __FILE__, __LINE__, g_cpulock_nesting);
        /*
         * 归零计数器避免后续 assert 重复触发，
         * 但保留 assert(0) 以便在调试器中设置断点。
         */
        g_cpulock_nesting = 0;
        assert(0 && "cpulock nesting leak");
    }
}
#endif
