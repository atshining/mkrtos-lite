# CONFIG_NO_HZ_IDLE — Full Tickless (Dynamic Tick) 设计文档

## 1. 概述

`CONFIG_NO_HZ_IDLE` 是 mkrtos-lite 的一项内核配置，用于启用 **full tickless（完全无周期 tick）** 模式，也称为 dynamic tick。

- **常规周期 tick 模式** (`CONFIG_NO_HZ_IDLE=n`)：SysTick 以固定频率 `CONFIG_SYS_SCHE_HZ` 周期中断，每个 tick 执行超时检查。无论系统是否空闲，CPU 都会被周期性唤醒。
- **full tickless 模式** (`CONFIG_NO_HZ_IDLE=y`)：SysTick 只在有下一个到期事件需要处理时才被编程为 one-shot 定时器。系统无待处理事件时，SysTick 关闭，CPU 可进入深度睡眠。

## 2. 设计目标

| 目标 | 说明 |
|------|------|
| **消除空闲时的周期性中断** | 无定时器/超时时，SysTick 完全关闭，CPU 可长眠 |
| **按需精确唤醒** | SysTick 被编程为距离下一个事件的时间，而非固定周期 |
| **兼容性** | 通过 `IS_ENABLED(CONFIG_NO_HZ_IDLE)` 条件编译，与周期 tick 模式共用同一套代码路径 |
| **与高精度定时器协同** | `CONFIG_HIGH_RES_TIMER` 提供纳秒级软件定时器，full tickless 基于其链表计算最近到期时间 |

## 3. 核心数据结构

定义于 [`mkrtos_knl/arch/cortex-m/systick.c`](../mkrtos_knl/arch/cortex-m/systick.c)：

```c
#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
static uint64_t g_systick_armed_ns;   // SysTick 当前 one-shot 的到期 ns
static uint32_t g_last_reload;        // g_time_ns 最近更新时 SysTick->LOAD 的快照
#endif
```

### 3.1 `g_systick_armed_ns`
- 记录当前 SysTick one-shot 的目标到期绝对时间（纳秒）
- 值 `0` 表示 SysTick 当前未 armed（已关闭）
- 用于 `systick_reprogram()` 判断是否需要重编程 SysTick

### 3.2 `g_last_reload`
- 记录 `g_time_ns` 最近一次更新时刻 `SysTick->LOAD` 的快照值
- `time_now_ns()` 利用 `(g_last_reload - SysTick->VAL)` 计算亚 tick 的时间增量
- 不受后续 `systick_arm()` one-shot 重编程的影响（重编程会改变 LOAD/VAL）

### 3.3 与周期模式的共用变量

```c
static uint64_t g_time_ns;            // 当前绝对时间（ns），两种模式共用
static uint32_t g_tick_period_ns;     // 每个 tick 的纳秒数
static uint32_t g_systick_periodic_load; // 周期模式下 SysTick->LOAD（full tickless 中用于初始参考）
static umword_t sys_tick_cnt;         // 系统 tick 计数
```

## 4. 时间推进机制

### 4.1 时间获取 — `time_now_ns()`

full tickless 模式的 `time_now_ns()` 实现在 [`systick.c:138-155`](../mkrtos_knl/arch/cortex-m/systick.c#L138-L155)：

```
┌──────────────────────────────────────────────────────────────┐
│                     time_now_ns() 流程                        │
├──────────────────────────────────────────────────────────────┤
│  1. cpulock_lock() 获取临界区保护                              │
│  2. 读取 g_time_ns 作为基础时间                                │
│  3. 检查 SysTick->CTRL.ENABLE:                                │
│     ├── ENABLE == 0 → SysTick 已停，直接返回 g_time_ns       │
│     └── ENABLE == 1 → 继续计算亚 tick 增量                    │
│  4. 读取 SysTick->VAL（当前倒计时值）                          │
│  5. 使用 g_last_reload 作为 LOAD 参考值                        │
│  6. 检查 COUNTFLAG（是否已归零重载）:                          │
│     ├── 已置位 → ns += cycles_to_ns(reload + 1)              │
│     └── 未置位 → ns += cycles_to_ns(reload - val)            │
│  7. cpulock_set() 恢复中断状态，返回 ns                        │
└──────────────────────────────────────────────────────────────┘
```

**关键设计点：** `g_last_reload` 而非 `SysTick->LOAD` 用作参考值。因为在 full tickless 模式下，`SysTick->LOAD` 会被 `systick_arm()` 反复重编程，而从 `g_last_reload` 可以看到上一次 `g_time_ns` 更新时 SysTick 是从哪个值开始向下计数的。

### 4.2 时间推进 — SysTick ISR 中的逻辑

```c
// systick.c:273-282, 中断处理中
SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;   // ① 立即关闭 SysTick

uint32_t elapsed_c = g_last_reload + 1;       // ② 用 g_last_reload 而非 LOAD 计算
uint64_t elapsed_ns = cycles_to_ns(elapsed_c);
g_time_ns += elapsed_ns;                      // ③ 累加经过的 ns
sys_tick_cnt += ns_to_ticks(elapsed_ns);      // ④ 转换为 tick 计数

g_systick_armed_ns = 0;                       // ⑤ 标记 SysTick 未 armed
```

与周期模式的差异（周期模式每次中断固定增加 `g_tick_period_ns` 和 `sys_tick_cnt++`）。

## 5. One-Shot 编程机制

### 5.1 事件源

full tickless 模式下，SysTick 被编程为距离 **最早的下一个到期事件** 的时间。事件来源有两个：

| 事件源 | 接口 | 数据结构 |
|--------|------|----------|
| **线程超时** | `thread_timeout_next_tick()` | `timeout_list`（按 `wakeup_tick` 升序） |
| **软件定时器** | `timer_next_expiry_ns()` | `timer_list`（按 `expiry_ns` 升序） |

### 5.2 `next_event_ns()` — 计算下一个到期时间

```c
// systick.c:178-189
static uint64_t next_event_ns(void)
{
    uint64_t timer_expiry = timer_next_expiry_ns();       // → ns, 0 = 无定时器
    uint64_t thread_expiry_ns = 0;
    umword_t next_tick = thread_timeout_next_tick();      // → ticks, 0 = 无超时
    if (next_tick != 0)
        thread_expiry_ns = (uint64_t)next_tick * g_tick_period_ns;

    if (timer_expiry == 0) return thread_expiry_ns;
    if (thread_expiry_ns == 0) return timer_expiry;
    return min(timer_expiry, thread_expiry_ns);           // 取两者中较早的
}
```

### 5.3 `systick_arm()` — 编程 SysTick one-shot

```c
// systick.c:191-224
static void systick_arm(uint64_t expiry_ns, uint64_t now_ns)
```

**流程：**

1. `g_time_ns = now_ns` — 吸收当前的亚 tick 时间
2. `g_last_reload = SysTick->LOAD` — 快照当前 LOAD
3. `NVIC_ClearPendingIRQ(SysTick_IRQn)` — 清除可能挂起的中断
4. **边界检查：**
   - `expiry_ns <= now_ns`：已到期或零延迟，设置 LOAD=2（最小有效值），立即触发
   - `delta_cycles > 0xFFFFFF`（24-bit 溢出）：截断为 0xFFFFFF
   - `delta_cycles < 2`：钳位为 2
5. `SysTick->VAL = 0` — 强制从新 LOAD 值开始倒数
6. `SysTick->CTRL |= ENABLE` — 启动 SysTick
7. `g_systick_armed_ns = expiry_ns` — 记录目标到期时间

### 5.4 `systick_program_next()` — 计算并编程下一个事件

```c
// systick.c:226-235
static void systick_program_next(uint64_t now_ns)
{
    uint64_t next_ns = next_event_ns();
    if (next_ns == 0) {
        // 无任何待处理事件 → 关闭 SysTick
        SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;
        g_systick_armed_ns = 0;
        return;
    }
    systick_arm(next_ns, now_ns);
}
```

**关键：** `next_event_ns() == 0` 表示两个事件链表均为空，此时 SysTick 被彻底关闭，CPU 可以进入深度睡眠状态（`wfi`），实现真正的 tickless idle。

## 6. 重编程接口 — `systick_reprogram()`

```c
// systick.c:237-259
void systick_reprogram(void)
```

这是 full tickless 的核心对外接口。当新的定时器启动、线程超时添加或现有定时器被修改/停止时，调用此函数以可能更新 SysTick 的 one-shot 到期时间。

**调用者：**
- `timer_start()` / `timer_start_periodic()` — 启动软件定时器后
- `timer_stop()` — 停止软件定时器后
- `thread_timeout_add()` — 添加线程超时后

**流程：**

```
┌─────────────────────────────────────────────────────────────┐
│                   systick_reprogram()                        │
├─────────────────────────────────────────────────────────────┤
│ 1. cpulock_lock()                                           │
│ 2. now_ns = time_now_ns()                                   │
│ 3. next_ns = next_event_ns()                                │
│ 4. 若 next_ns == 0 (无事可做):                               │
│    → 关闭 SysTick，g_systick_armed_ns = 0，返回             │
│ 5. 若 g_systick_armed_ns == 0 (SysTick 当前未 armed)         │
│    或 next_ns < g_systick_armed_ns (新事件更早):             │
│    → 关闭 SysTick，以 next_ns 重新 arm（更早唤醒）           │
│ 6. 否则：不操作（当前 armed 的目标已是最早事件）             │
│ 7. cpulock_set()                                            │
└─────────────────────────────────────────────────────────────┘
```

**设计要点：** 只在 `next_ns < g_systick_armed_ns` 时才重新编程，避免不必要的 SysTick 操作。`g_systick_armed_ns` 起到了缓存/去抖的作用。

## 7. 完整生命周期示意

```
        ┌──────────────────────────────────────────────────────┐
        │              全系统事件循环                            │
        └──────────────────────────────────────────────────────┘

  1. 某线程调用 timer_start(tmr, 100ms) 或 thread_timeout_add(th, 50 ticks)
          │
          ▼
  2. timer_start() / thread_timeout_add() 内部:
          │
          ├── 将事件插入链表
          └── 调用 systick_reprogram()
                    │
                    ▼
  3. systick_reprogram():
          │
          ├── 计算 next_event_ns()
          ├── 若非零且早于当前 armed → systick_arm(expiry, now)
          └── 若为零 → 关闭 SysTick
                    │
                    ▼
  4. CPU 运行到 idle 线程 → wfi (睡眠)
          │
          ▼
  5. SysTick one-shot 到期 → 中断唤醒
          │
          ▼
  6. SysTick_Handler():
          │
          ├── 关闭 SysTick
          ├── 累加 g_time_ns / sys_tick_cnt
          ├── thread_timeout_check() → 处理到期的线程超时
          ├── timer_process_expired() → 处理到期的软件定时器
          ├── systick_program_next() → 编程下一个事件（或关闭 SysTick）
          └── 如需调度 → thread_schedule()
                    │
                    ▼
  7. 若有新事件 → 回到步骤 4 (arm → wfi → 到期...)
     若无事件   → 回到步骤 4 (SysTick 关闭 → wfi 直到外部 IRQ 唤醒)
```

## 8. 与周期模式的对比

| 特性 | 周期模式 (NO_HZ_IDLE=n) | Full Tickless (NO_HZ_IDLE=y) |
|------|--------------------------|------------------------------|
| SysTick 行为 | 固定周期 (CONFIG_SYS_SCHE_HZ) | 按需 one-shot |
| ISR 中时间计数 | `sys_tick_cnt += 1` | 按实际经过周期数累加 |
| time_now_ns() LOAD 引用 | `g_systick_periodic_load` (常量) | `g_last_reload` (动态快照) |
| 空闲时 CPU | 被每个 tick 中断唤醒 | SysTick 关闭，持续睡眠 |
| `systick_reprogram()` | 空函数 | 重新计算并 arm SysTick |
| ISR 出口 | 直接返回 | `systick_program_next()` 计算下一个事件 |
| `time_advance_to()` 测试模拟 | `SysTick->VAL = period_load` (重置) | 彻底关闭 SysTick |

## 9. 测试支持

在 [`time_advance_to()`](../mkrtos_knl/arch/cortex-m/systick.c#L72-L88) 中，full tickless 模式采用特殊行为：

```c
void time_advance_to(uint64_t target_ns)
{
    if (target_ns > g_time_ns) {
        g_time_ns = target_ns;
#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
        // 彻底停掉 SysTick，避免硬件中断干扰测试确定性
        SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;
        NVIC_ClearPendingIRQ(SysTick_IRQn);
#else
        // 周期模式：仅重置 VAL
        SysTick->VAL = g_systick_periodic_load;
#endif
    }
}
```

设计原因：测试中使用 `time_advance_to()` 模拟时间流逝以验证定时器行为。full tickless 模式下硬件 SysTick 若仍在运行，会产生意外中断干扰测试的确定性，因此直接关闭它。`time_now_ns()` 在 `ENABLE=0` 时直接返回 `g_time_ns`，保证测试的一致性。

测试后通过 `time_reset_ns()` 重新同步到硬件 DWT 周期计数器。

## 10. 与 CONFIG_HIGH_RES_TIMER 的关系

`CONFIG_HIGH_RES_TIMER` 提供纳秒级软件定时器（[timer.h](../mkrtos_knl/inc/knl/timer.h) / [timer.c](../mkrtos_knl/src/knl/timer.c)），`CONFIG_NO_HZ_IDLE` 依赖其 `timer_next_expiry_ns()` 接口来计算下一个 one-shot 到期时间。

两者正交但协同工作：
- `CONFIG_HIGH_RES_TIMER` 独立于 tick 模式，也可在周期 tick 下使用
- `CONFIG_NO_HZ_IDLE` 需要**至少一种**事件源来决策 one-shot 到期时间，线程超时是必须的，`CONFIG_HIGH_RES_TIMER` 是第二事件源

## 11. 关键技术债务

| 编号 | 问题 | 位置 | 影响 |
|------|------|------|------|
| TD-1 | **systick_arm 中 LOAD=2 的溢出窗口** | `systick.c:206-210` | 当 `expiry_ns <= now_ns` 时用 LOAD=2，这意味着只给了一个最小计数值。若 ISR 延迟超过 2 个周期，`g_last_reload=2` 会导致 `elapsed_c = 3` 的计算仍然近似正确，但此设计假设中断延迟极小。在高中断负载下可能有微小时间漂移。 |
| TD-2 | **g_time_ns 回绕处理** | `systick.c:24` / `timer.c:184` | `g_time_ns` 为 64-bit，在 CPU 运行频率下约 584 年才会回绕，但 timer 中使用了有符号比较 `(int64_t)(tmr->expiry_ns - now_ns)` 来处理回绕。两者计算假设一致，但未在 `next_event_ns()` 中显式处理。 |
| TD-3 | **无 idle 回调机制** | 全局 | 当前 full tickless 关闭 SysTick 后依赖外部 IRQ 唤醒（如串口、GPIO）。无 `cpu_sleep()` 的显式调用接口或 idle hook 来配置低功耗模式，这需要上层应用自行集成。 |
| TD-4 | **systick_reprogram 中的 TOCTOU** | `systick.c:243-244` | `time_now_ns()` 完成后到 `systick_arm()` 调用之间，理论上可能有高优先级中断插入新的定时器。虽然 `systick_reprogram` 在关中断环境下运行（`cpulock_lock`），但需确保所有定时器注册路径也使用相同锁。当前 timer 路径已加锁，但应文档化此前提。 |
| TD-5 | **deltacycles 截断丢失精度** | `systick.c:215` | 当 `delta_cycles > 0xFFFFFF` 时截断到 0xFFFFFF。在 120 MHz 下，0xFFFFFF 周期 ≈ 139.8 ms。这意味着单次 one-shot 最长只能约 140 ms，更远的到期事件需要通过中间中断"接力"（arm → 到期 → program_next → 重新 arm）。这是 24-bit SysTick 的硬件限制，但未在文档中明确说明。 |

## 12. 配置依赖

```
CONFIG_NO_HZ_IDLE=y          # 启用 full tickless
  ├── 依赖 CONFIG_SYS_SCHE_HZ  (tick 频率, 用于 ns ↔ ticks 转换)
  ├── 协同 CONFIG_HIGH_RES_TIMER (软件定时器作为事件源)
  └── 不影响 CONFIG_PRIO_MAX 等其他配置
```

## 13. 相关文件索引

| 文件 | 角色 |
|------|------|
| `mkrtos_knl/arch/cortex-m/systick.c` | SysTick 驱动，full tickless 核心实现 |
| `mkrtos_knl/arch/inc/arch.h` | `systick_reprogram()`, `time_now_ns()` 等声明 |
| `mkrtos_knl/inc/knl/thread.h` | `thread_timeout_next_tick()` 声明 |
| `mkrtos_knl/src/knl/thread.c` | 线程超时链表实现 |
| `mkrtos_knl/inc/knl/timer.h` | `timer_next_expiry_ns()` 声明 |
| `mkrtos_knl/src/knl/timer.c` | 高精度定时器链表实现 |
| `mkrtos_knl/src/knl/wait.c` | `schedule_timeout()`, 基于 timer 实现超时等待 |
| `mkrtos_knl/inc/knl/time.h` | ticks ↔ ns ↔ ms 转换工具 |
| `mkrtos_knl/src/knl/mutex.c` | mutex 超时等待，间接触发 systick_reprogram |
