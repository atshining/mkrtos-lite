# 高精度软件定时器模块

## 1. 概述

基于 SysTick 的 64-bit 纳秒精度软件定时器。定时器回调在 SysTick ISR 上下文中执行（关中断环境），因此回调必须简短，避免长时间关中断。

核心文件：
- [timer.h](mkrtos_knl/inc/knl/timer.h) — 类型定义与公共 API
- [timer.c](mkrtos_knl/src/knl/timer.c) — 定时器模块实现
- [systick.c](mkrtos_knl/arch/cortex-m/systick.c) — 时间基准 + nohz 支持
- [time.h](mkrtos_knl/inc/knl/time.h) — 时间单位转换辅助

```
Kconfig 选项:
  CONFIG_HIGH_RES_TIMER  — 启用高精度软件定时器（默认 y）
  CONFIG_NO_HZ_IDLE      — 启用 tickless idle（依赖 HIGH_RES_TIMER，默认 n）
```

## 2. 架构分层

```
┌──────────────────────────────────────────────────┐
│                   用户代码                         │
│  timer_init / timer_start / timer_stop            │
│  timer_start_periodic / timer_is_active           │
└──────────────────────┬───────────────────────────┘
                       │
┌──────────────────────┴───────────────────────────┐
│              定时器模块 (timer.c)                   │
│                                                   │
│  timer_list: 全局升序链表 (按 expiry_ns)            │
│  timer_insert_sorted() — 有序插入                  │
│  timer_process_expired() — 到期处理                │
│  timer_next_expiry_ns() — 下次到期查询              │
└──────────────────────┬───────────────────────────┘
                       │ time_now_ns()
┌──────────────────────┴───────────────────────────┐
│            时间基准 (systick.c)                     │
│                                                   │
│  g_time_ns          — 64-bit 单调纳秒计数器         │
│  time_now_ns()      — 高精度当前时间                │
│  time_advance_to()  — 测试模拟时间推进               │
│  SysTick_Handler()  — tick 中断处理                │
└──────────────────────────────────────────────────┘
```

## 3. 时间基准

### 3.1 核心变量

| 变量 | 类型 | 说明 |
|------|------|------|
| `g_time_ns` | `uint64_t` | 单调纳秒计数器，每个 SysTick tick 递增 `g_tick_period_ns` |
| `g_tick_period_ns` | `uint32_t` | 每个 tick 的纳秒数 = 1e9 / CONFIG_SYS_SCHE_HZ |
| `g_systick_periodic_load` | `uint32_t` | 周期模式 SysTick LOAD 值 = sys_clk / CONFIG_SYS_SCHE_HZ |
| `sys_tick_cnt` | `umword_t` | 粗粒度 tick 计数器（向后兼容） |

### 3.2 定点数转换（避免 64-bit 除法）

项目使用 `-nostdlib`，无 `__aeabi_uldivmod`。所有 cycles ↔ ns ↔ ticks 转换通过预计算的 32-bit 定点数乘法实现：

```
SHIFT = 22  (保证 1000<<22 < 2^32)

g_cycles_to_ns_fp  = (1000 << 22) / mhz       cycles → ns 乘数
g_ns_to_cycles_fp  = (mhz << 22) / 1000        ns → cycles 乘数
g_ns_to_tick_mult  = (2^32 - 1) / tick_period   ns → ticks 乘数

转换公式:
  cycles → ns :  ns  = (cycles * g_cycles_to_ns_fp) >> 22
  ns → cycles :  cyc = (ns * g_ns_to_cycles_fp) >> 22
  ns → ticks  :  tck = (ns * g_ns_to_tick_mult) >> 32
```

**精度验证**（120MHz 为例）：

| 转换 | 计算结果 | 精确值 | 误差 |
|------|---------|--------|------|
| 120000 cycles → ns | 999,999 ns | 1,000,000 ns | < 0.01% |
| 139,810,000 ns → cycles | 16,777,207 | 16,777,200 | < 0.01% |

### 3.3 `time_now_ns()` 实现细节

```c
uint64_t time_now_ns(void)
{
    status = cpulock_lock();           // 关中断保证原子读
    ns = g_time_ns;                    // 累加的 tick 边界时间
    val = SysTick->VAL;                // 当前计数器值

    reload = g_systick_periodic_load;  // LOAD + 1（完整 tick 周期）

    // COUNTFLAG 补偿：若硬件已回绕但 ISR 未处理
    if (SysTick->CTRL & COUNTFLAG) {
        ns += g_tick_period_ns;        // 补一个完整 tick
        val = reload;                  // 用 reload 值继续计算
    }

    cpulock_set(status);

    ns += cycles_to_ns(reload - val);  // 加上当前 tick 内已流逝部分
    return ns;
}
```

**为什么 `reload = g_systick_periodic_load = SysTick->LOAD + 1`**：

SysTick 计数从 LOAD 到 0 共 LOAD+1 个周期。若 `reload` 等于 LOAD，则当 counter = LOAD 时 `reload - val = 0`，漏算 1 个周期。因此 `reload = LOAD + 1` 确保精度。

## 4. 定时器结构

### 4.1 状态机

```
                    timer_start() / timer_start_periodic()
  TIMER_STOPPED ─────────────────────────────────────────► TIMER_RUNNING
       ▲                                                      │
       │                                       timer_process_expired()
       │    timer_stop()                                       │
       ├──────────────────────────────────────────────────────┤
       │                                                      │
       │    timer_stop() (from callback)                      │
       ├──────────────────────────┐                           │
       │                          ▼                           ▼
       │                    TIMER_FIRED ◄─────────────────────┘
       │                          │
       │     回调未修改状态        │  回调中调了 timer_start()
       │    (恢复正确状态)         │  (状态已改为 RUNNING)
       │                          │
       └──────────────────────────┘
```

**三个状态**：
- `TIMER_STOPPED (0)` — 未激活，不在链表中
- `TIMER_RUNNING (1)` — 运行中，在定时器链表中
- `TIMER_FIRED (2)` — 回调正在执行中（防链表重复插入的保护状态）

### 4.2 定时器结构体

```c
typedef struct timer {
    slist_head_t      node;       // 链表节点（嵌入结构体）
    uint64_t          expiry_ns;  // 绝对到期时间 (ns)
    uint64_t          period_ns;  // 0=单次, >0=周期
    timer_callback_t  callback;   // 回调函数
    void             *arg;        // 回调参数
    enum timer_state  state;      // 当前状态
} timer_t;
```

**设计要点**：`timer_t` 设计为嵌入用户结构体使用（类似 `sched_t` 嵌入 `thread_t`），内存由调用者管理，无动态分配。

## 5. 核心算法

### 5.1 有序插入 `timer_insert_sorted()`

遍历全局 `timer_list`（按 `expiry_ns` 升序），找到第一个过期时间更大的节点，插入到其前面。若未找到（到期时间最晚），追加到链表末尾。

```c
static void timer_insert_sorted(timer_t *tmr)
{
    timer_t *entry;
    slist_foreach(entry, &timer_list, node) {
        if (tmr->expiry_ns < entry->expiry_ns) {
            slist_add(entry->node.prev, &tmr->node);  // 插入到 entry 前
            return;
        }
    }
    slist_add_append(&timer_list, &tmr->node);  // 末尾
}
```

链表始终保持有序：`head → T1(最早到期) → T2 → ... → Tn(最晚到期) → head`。

### 5.2 到期处理 `timer_process_expired()`

```c
void timer_process_expired(uint64_t now_ns)
{
    while (!slist_is_empty(&timer_list)) {
        tmr = container_of(slist_first(&timer_list), timer_t, node);

        // 有符号比较正确处理 64-bit 回绕
        if ((int64_t)(tmr->expiry_ns - now_ns) > 0)
            break;  // 链表有序，后续均未到期

        slist_del(&tmr->node);       // ① 从链表移除
        slist_init(&tmr->node);

        if (tmr->period_ns > 0) {
            // ② 周期定时器：重装载并重新插入
            tmr->expiry_ns += tmr->period_ns;
            if ((int64_t)(tmr->expiry_ns - now_ns) <= 0)
                tmr->expiry_ns = now_ns + tmr->period_ns;  // 防堆积
            timer_insert_sorted(tmr);
        } else {
            tmr->state = TIMER_STOPPED;
        }

        if (tmr->callback) {
            tmr->state = TIMER_FIRED;      // ③ 防重入保护
            tmr->callback(tmr, tmr->arg);   // ④ 执行回调

            if (tmr->state == TIMER_FIRED)  // ⑤ 回调未修改状态
                tmr->state = (period_ns > 0) ? RUNNING : STOPPED;
        }

        now_ns = time_now_ns();  // ⑥ 刷新时间（捕获回调中新增的零超时定时器）
    }
}
```

**关键设计决策**：

1. **周期重装载在回调之前**（② 在 ④ 之前）：确保周期定时器在回调触发期间仍保持在链表中。若回调调用 `timer_stop()`，由 `timer_stop` 处理移除。

2. **`TIMER_FIRED` 防重入状态**（③）：`timer_stop` / `timer_start` / `timer_start_periodic` 均检查 `state == TIMER_RUNNING || state == TIMER_FIRED`，确保在回调中操作定时器时能正确从链表移除旧节点。

3. **`now_ns` 刷新**（⑥）：每次回调后重新获取当前时间，确保回调中通过 `timer_start(tmr, 0)` 启动的零超时定时器能在同一次 `timer_process_expired` 调用中立即触发。

### 5.3 零超时定时器处理

`timer_start(tmr, 0)` 在回调中使用 `time_now_ns()` 计算 `expiry_ns`。若不用 ⑥ 刷新 `now_ns`，`time_now_ns()` 可能因硬件 SysTick 计数器流逝而略大于函数入参 `now_ns`，导致 `expiry_ns > now_ns`，零超时定时器被推迟到下一个 tick。

**解决方案**：在每次回调后执行 `now_ns = time_now_ns()`，确保下一轮循环的比较基准不低于回调中 `timer_start` 使用的时间。

## 6. SysTick ISR 处理流程

```
SysTick 中断触发
       │
       ▼
SysTick_Handler()
  ├─ (void)SysTick->CTRL          // 清零 COUNTFLAG
  ├─ 更新 g_time_ns              // 周期模式: += g_tick_period_ns
  ├─ 更新 sys_tick_cnt           // 粗粒度 tick +1
  ├─ thread_timeout_check()      // 检查线程超时
  ├─ timer_process_expired()     // 处理到期软件定时器 ← 本模块核心
  └─ if (need_sched)             // 仅在线程超时唤醒时才调度
         thread_schedule()
```

**中断安全**：整个 ISR 在关中断环境下执行。`timer_start`/`timer_stop` 在非 ISR 上下文调用时自带 `cpulock_lock`，保证与 ISR 的互斥。

## 7. Tickless Idle (nohz)

### 7.1 原理

当系统空闲（仅 idle 线程可运行）时，无需每个 tick 都产生 SysTick 中断。改为：
1. 计算下一次需要唤醒的时间（软件定时器到期 或 线程超时）
2. 将 SysTick 编程为 one-shot 模式，到期时间为上述时间
3. 执行 WFI 休眠
4. SysTick 在目标时间唤醒 CPU

### 7.2 调用流程

```
cpu_sleep() 之前:
  nohz_prepare_idle()
    ├─ 检查 max_prio > 0? → 有就绪线程，退出
    ├─ 计算 next_expiry = min(timer_next, thread_timeout_next)
    ├─ delta_ns = next_expiry - now_ns
    ├─ 转换为 cycles，钳制到 24-bit
    ├─ SysTick->LOAD = delta_cycles
    ├─ SysTick->VAL = 0
    └─ g_systick_one_shot = TRUE

cpu_sleep() 之后:
  nohz_resume_idle()
    ├─ 若 COUNTFLAG 已置位 → ISR 已处理，无需额外操作
    ├─ 若 COUNTFLAG 未置位 → 外部 IRQ 提前唤醒
    │   └─ 累加已流逝的部分时间
    └─ 恢复周期模式 SysTick->LOAD / VAL
```

## 8. 测试模拟框架

### 8.1 `timer_simulate_expiry()`

测试不依赖真实 SysTick 中断，通过模拟时间推进来验证定时器行为：

```c
static void timer_simulate_expiry(uint64_t now_ns)
{
    mword_t status = cpulock_lock();
    time_advance_to(now_ns);          // ① 推进 g_time_ns 并重置 SysTick->VAL
    timer_process_expired(now_ns);    // ② 处理到期定时器
    cpulock_set(status);
}
```

`time_advance_to()` 同时将 `SysTick->VAL` 置为 `g_systick_periodic_load`，使 `time_now_ns()` 返回精确的模拟时间。

### 8.2 测试覆盖

| 测试 | 覆盖场景 |
|------|---------|
| `timer_init` | 初始化状态验证 |
| `timer_one_shot` | 单次定时器基本触发 |
| `timer_periodic` | 周期定时器多次触发 |
| `timer_stop_before_expiry` | 到期前停止 |
| `timer_restart_in_callback` | 回调中重启 |
| `timer_mixed_types` | 单次+周期共存 |
| `timer_multiple_periodic` | 多周期定时器 |
| `timer_stop_cross_callback` | 回调中互停 |
| `timer_switch_to_oneshot` | 周期→单次切换 |
| `timer_all_fire_at_once` | 同时到期批量处理 |
| `timer_zero_timeout` | 零超时立即触发 |
| `timer_zero_timeout_from_cb` | 回调中启动零超时 |
| `timer_immediate_periodic_rearm` | 周期重装漂移修正 |
| `timer_long_period` | 大周期值 |
| `timer_list_order_after_reinsert` | 重插后链表有序性 |
| `timer_next_expiry_ns` | 下次到期时间查询 |
| `timer_time_now_monotonic` | 时间单调性 |

## 9. 已知问题与修复记录

### 9.1 `TIMER_FIRED` 状态下的链表双重插入

**问题**：`timer_process_expired` 周期分支在回调前重装并重新插入链表，状态变为 `TIMER_FIRED`。回调中 `timer_stop()` 只检查 `TIMER_RUNNING`，无法移除节点；随后 `timer_start()` 再次插入同一节点 → 链表自环损坏。

**修复**：`timer_stop` / `timer_start` / `timer_start_periodic` 的移除条件从 `state == TIMER_RUNNING` 改为 `state == TIMER_RUNNING || state == TIMER_FIRED`。

### 9.2 零超时定时器未立即触发

**问题**：回调中 `timer_start(tmr, 0)` 使用 `time_now_ns()` 计算 expiry，而 `timer_process_expired` 使用旧的 `now_ns` 参数比较。由于硬件 SysTick 计数器在两次调用间递减，`expiry_ns > now_ns` 导致零超时定时器被延迟。

**修复**：`timer_process_expired` 在每次回调后刷新 `now_ns = time_now_ns()`，确保下一轮比较基准不早于回调中使用的时刻。

## 10. API 使用示例

```c
// 1. 定义定时器（嵌入或独立）
timer_t my_timer;

// 2. 回调函数
static void my_callback(timer_t *tmr, void *arg)
{
    // 关中断环境！保持简短
    int *counter = (int *)arg;
    (*counter)++;

    // 可在回调中操作定时器
    if (*counter >= 10) {
        timer_stop(tmr);  // 停止周期定时器
    }
}

// 3. 初始化
int count = 0;
timer_init(&my_timer, my_callback, &count);

// 4a. 启动单次定时器（100ms 后触发一次）
timer_start(&my_timer, 100000000ULL);

// 4b. 启动周期定时器（每 50ms 触发）
timer_start_periodic(&my_timer, 50000000ULL);

// 5. 查询状态
if (timer_is_active(&my_timer)) { ... }

// 6. 停止
timer_stop(&my_timer);
```
