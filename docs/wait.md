# wait 模块 — 通用等待队列与超时等待设计文档

## 1. 概述

wait 模块提供 RTOS 中最常用的同步原语基础设施：

| 组件 | 功能 |
|------|------|
| `schedule_timeout(ticks)` | 阻塞当前线程指定 tick 数，返回剩余 tick（0 = 超时到期） |
| `wait_queue_t` + `wake_up` | FIFO 等待队列，唤醒第一个等待者 |
| `wait_event(wq, cond)` | 条件等待（无限等待） |
| `wait_event_timeout(wq, cond, timeout)` | 条件等待（带超时） |

## 2. 设计目标

1. **full-tickless 原生适配**：超时基于高精度 `timer_t`（纳秒级），不依赖周期性 tick。
2. **上下文安全**：`wake_up` / `wake_up_all` 可在线程和 ISR 中安全调用。
3. **调度决策外置**：所有 wait 函数**只返回是否需调度（`bool_t`）**，不在内部做上下文切换。由调用者（ISR 末尾或线程上下文）统一决策。
4. **线程安全**：`cpulock` 保护所有对链表和线程状态的并发访问。

## 3. 核心数据结构

### 3.1 `wait_queue_t` — 等待队列

```c
// wait.h:29-32
typedef struct wait_queue
{
    slist_head_t wait_list; // 等待者链表（通过 thread_t.wait_node 链接）
} wait_queue_t;
```

- 循环双向链表，FIFO 顺序（`slist_add_append`）
- 等待者通过 `thread_t.wait_node` 挂入
- 线程同时设置 `thread_t.blocking_wq` 指向所属队列

### 3.2 `thread_t` 中的 wait 相关字段

```c
// thread.h
slist_head_t wait_node;       // 同步对象等待链表节点
struct mutex *blocking_mutex; // 当前阻塞的互斥锁（NULL = 未阻塞于 mutex）
struct wait_queue *blocking_wq; // 当前阻塞的等待队列（NULL = 未阻塞于 wq）
timer_t sleep_timer;          // 用于 schedule_timeout 的高精度定时器
```

### 3.3 超时机制：`sleep_timer`

每个线程内嵌一个 `timer_t sleep_timer`，`schedule_timeout` 复用它（而非每次动态分配）：

```
thread_t.sleep_timer
  ├── callback: timeout_wake_cb  ← 到时间后把线程加回就绪队列
  ├── period_ns: 0 (单次)
  └── state:     TIMER_RUNNING → TIMER_FIRED → TIMER_STOPPED
```

## 4. 核心 API 设计

### 4.1 `schedule_timeout(ticks)` — 阻塞当前线程

[`wait.c:65-117`](../mkrtos_knl/src/knl/wait.c#L65-L117)

```
schedule_timeout(ticks):
  cpulock_lock()
  start = sys_tick_cnt_get()

  set state → SUSPEND
  scheduler_del(cur)          ← 从就绪队列移除

  if ticks > 0:
    设置 sleep_timer.callback = timeout_wake_cb
    timer_start(sleep_timer, ticks_to_ns(ticks))  ← 启动高精度超时

  if ticks == 0:
    不启动定时器            ← 永久等待，仅能被 wake_up 唤醒

  thread_schedule()           ← 上下文切换，挂起
  ═══════════ 被唤醒 ═══════════
  if ticks > 0:
    timer_stop(sleep_timer)
    now = sys_tick_cnt_get()
    remaining = (elapsed >= ticks) ? 0 : (ticks - elapsed)
    return remaining          ← 0 = 超时, >0 = 提前唤醒（剩余 tick）
  return 1                    ← 永久等待被外部唤醒
```

### 4.2 `wake_up(wq)` — 唤醒第一个等待者

[`wait.c:122-174`](../mkrtos_knl/src/knl/wait.c#L122-L174)

```
wake_up(wq):
  cpulock_lock()
  if wait_list 为空 → return FALSE

  从 wait_list 摘除第一个 waiter
  timer_stop(waiter->sleep_timer)  ← 取消可能存在的超时定时器
  waiter->blocking_wq = NULL

  if waiter 尚未 READY:
    scheduler_add(waiter)          ← 加入就绪队列
    need_resched = TRUE  (或优先级高于当前线程)

  cpulock_set()

  return need_resched   ← 由调用者决定是否 thread_schedule()
```

**关键设计**：`wake_up` 返回 `bool_t`，不在内部调用 `thread_schedule()`。调用者负责：
- 线程上下文：`if (wake_up(wq)) thread_schedule();`
- ISR 上下文：返回值向上传递，最终由 ISR 末尾统一切换

### 4.3 `wake_up_all(wq)` — 唤醒所有等待者

[`wait.c:183-233`](../mkrtos_knl/src/knl/wait.c#L183-L233)

与 `wake_up` 相同逻辑，遍历整个 `wait_list`，逐个唤醒。

### 4.4 `wait_event` / `wait_event_timeout` — 条件等待宏

```c
#define wait_event_timeout(wq, condition, timeout_ticks)
    ({
        umword_t __ret = (timeout_ticks);
        while (!(condition) && __ret > 0)
            __ret = __wait_event_sleep(wq, __ret);
        __ret;
    })

#define wait_event(wq, condition)
    wait_event_timeout(wq, condition, 0)
```

- 反复检查条件 → 睡眠 → 再检查
- 防止虚假唤醒：条件为真时立即返回
- `wait_event`（timeout=0）：无限等待，仅靠条件满足退出

### 4.5 `__wait_event_sleep(wq, timeout)` — 原子添加 + 挂起

[`wait.c:240-276`](../mkrtos_knl/src/knl/wait.c#L240-L276)

```
__wait_event_sleep(wq, timeout):
  cpulock_lock()
  blocking_wq = wq
  slist_add_append(wq, cur)    ← 加入等待队列

  ⚠ 不释放 cpulock 直接进入 schedule_timeout
     (防止 wake_up 在加入队列和挂起之间抢先 → 死锁)

  remaining = schedule_timeout(timeout)

  醒来后仍在锁内:
  if blocking_wq == wq:
    从队列摘除自身            ← 超时情况，主动离开队列
    blocking_wq = NULL
  cpulock_set()
  return remaining
```

## 5. 调度决策链（bool_t 传递）

所有调度决策通过返回值向上传递，不中途切换：

```
SysTick_Handler
  │
  ├── need_sched  = thread_timeout_check()    // → bool_t
  └── need_sched |= timer_process_expired()
                     │
                     └── 每个回调 → timeout_wake_cb()   // → bool_t
                                    │
                                    └── scheduler_add() // 加入就绪队列
                                       返回 TRUE (需重调度)
                     │
                     └── 其他回调 → wake_up(wq)          // → bool_t
                      
  if (need_sched) thread_schedule()  ← 唯一的切换点
```

```
线程上下文:
  wake_up(wq) → need_sched = TRUE
  if (need_sched) thread_schedule()  ← 调用者切换
```

## 6. 并发安全分析

### 6.1 cpulock 保护区间

| 操作 | 锁区间 |
|------|--------|
| `wake_up` / `wake_up_all` | 整个函数体（摘除 + timer_stop + scheduler_add） |
| `__wait_event_sleep` | 从添加到队列 → schedule_timeout → 醒来后清理（全程持锁） |
| `schedule_timeout` | timer_start + suspend + 醒来后 timer_stop |

### 6.2 关键竞态修复：WAIT-1（已修复）

**问题**：`__wait_event_sleep` 释放锁后 `wake_up` 可能抢先完成唤醒，导致 `schedule_timeout(0)` 永久挂起。

```
修复前:
  lock → 加队列 → UNLOCK → schedule_timeout → LOCK → 清理
           ↑ wake_up 可在此窗口抢先

修复后:
  lock → 加队列 → schedule_timeout → 清理 → unlock
           ↑ 全程持锁，wake_up 不可插队
```

### 6.3 `wake_up` + `schedule_timeout` 并发

场景：Thread A 在 `schedule_timeout(50)` 中挂起，Thread B 调用 `wake_up(A)`。

```
Thread A                              ISR / Thread B
══════════                               ══════════════
schedule_timeout(50):
  lock
  set SUSPEND
  timer_start(50ms)
  thread_schedule() → 挂起
                                        wake_up(A):
                                          lock
                                          slist_del(A)
                                          timer_stop(A.sleep_timer)
                                          blocking_wq = NULL
                                          scheduler_add(A)
                                          unlock
                                          return TRUE → 调 thread_schedule
A 被调度:
  timer_stop (已是 STOPPED, no-op)
  elapsed < 50 → remaining > 0
  return remaining   ← 剩余 tick 数
```

`wake_up` 的 `timer_stop` 已取消超时定时器，`schedule_timeout` 醒来后 `timer_stop` 为 no-op（状态已是 STOPPED）。剩余时间计算基于 `sys_tick_cnt` 差值。✓

### 6.4 sleep_timer 回调 + wake_up 并发

```
SysTick ISR (timer_process_expired)     其他 ISR
══════════════════════════════════         ════════
timeout_wake_cb(A):
  A state: SUSPEND → TRUE
  scheduler_add(A)
  return TRUE (need_sched)
                                          wake_up(A):
                                            A state: READY → 跳过 scheduler_add
                                            blocking_wq = NULL
                                            timer_stop (已是 STOPPED, no-op)

timer_process_expired 继续循环
ISR 末尾: need_sched |= TRUE → thread_schedule()
```

`timeout_wake_cb` 先于 `wake_up` 将线程加入就绪队列，`wake_up` 检测到 `READY` 后跳过重复添加。两者通过线程状态（READY）天然互斥。✓

## 7. 生命周期示意

### 7.1 `schedule_timeout(50)` 正常超时

```
线程 A                         SysTick ISR
══════                          ══════════
schedule_timeout(50):
  lock
  timer_start(50 ticks)
  thread_schedule() → 挂起
  ↓                             50 ticks 后:
                                 更新 g_time_ns / sys_tick_cnt
                                 timer_process_expired()
                                   → timeout_wake_cb
                                   → 加回就绪队列
                                 need_sched = TRUE
                                 thread_schedule() → 切回 A
  醒来:
    timer_stop
    elapsed=50, remaining=0
    unlock
    return 0 ← 超时到期
```

### 7.2 `wait_event_timeout(wq, data_ready, 100)` 被提前唤醒

```
线程 A                          生产者 B
══════                          ═══════
__wait_event_sleep(wq, 100):
  lock
  blocking_wq = wq
  slist_add_append(wq, A)
  schedule_timeout(100):
    timer_start(100 ticks)
    thread_schedule() → 挂起
                                wake_up(wq):
                                  lock
                                  slist_del(A)
                                  timer_stop(A.sleep_timer)
                                  A.blocking_wq = NULL
                                  scheduler_add(A)
                                  unlock
                                  return TRUE
                                thread_schedule() → 切回 A
  醒来:
    timer_stop (no-op)
    elapsed=30, remaining=70
    unlock
    return 70

__wait_event_sleep:
  blocking_wq == NULL → 跳过清理
  return 70

wait_event_timeout 宏:
  data_ready == TRUE → 退出循环
  return 70 ← 提前唤醒，剩余 70 tick
```

## 8. 关键约束

| 约束 | 说明 |
|------|------|
| **idle 线程不得调用** | idle 线程（prio = `THREAD_KNL_PRIO`）调用 `schedule_timeout` 会将其移出就绪队列，系统无线程可调度 |
| **辅助线程优先级** | 测试中辅助线程优先级必须 > `THREAD_KNL_PRIO`，确保立即调度 |
| **回调在 ISR 上下文** | `sleep_timer` 的回调 `timeout_wake_cb` 在 SysTick ISR 中执行，关中断环境 |
| **不持有锁调用唤醒** | `wake_up` / `wake_up_all` 内部获取 `cpulock`，调用者不应已持锁 |

## 9. 与 mutex 模块的关系

`mutex_lock_inner` 使用 `schedule_timeout` 实现带超时的互斥锁等待：

```
mutex_lock_timeout(mutex, timeout_ms):
  lock
  快速路径: holder == NULL → 直接获取 ✓
  慢速路径:
    slist_add_sorted(mutex.wait_list, cur)  ← 加入 mutex 等待队列
    cur->blocking_mutex = mutex
    schedule_timeout(time_ms_to_ticks(ms))  ← 挂起
  醒来:
    if mutex->holder == cur:  ← 被 mutex_unlock 唤醒，已获取锁
        return 0
    else:                     ← 超时，从 mutex 等待队列摘除自身
        slist_del(cur)
        return -ETIMEDOUT
```

两种唤醒路径通过 `blocking_mutex` 字段区分：
- **unlock 路径**：`mutex_unlock` 调用 `timer_stop` 停止超时 → 将 `holder` 设为 waiter → 线程醒来检查 `holder == cur` → 返回 0
- **超时路径**：`timeout_wake_cb` 唤醒线程 → `holder != cur` → 从等待队列摘除 → 返回 `-ETIMEDOUT`

两者互不干扰，因为 `timer_stop` 对已 STOPPED 的定时器是 no-op（符合我们之前的 timer 模块修复）。

## 10. 异常唤醒

### 10.1 概述

除通过等待队列的正常唤醒外，内核支持两种**异常唤醒**机制，允许直接向线程发送唤醒信号：

| 机制 | 状态标志 | `schedule_timeout` 返回值 | 用途 |
|------|----------|--------------------------|------|
| 信号唤醒 | `THREAD_WAKEUP_SIGNAL` | `-EINTR` | 类似 POSIX 信号，打断当前等待 |
| 强制唤醒 | `THREAD_WAKEUP_FORCE` | `-ECANCELED` | 线程死亡/对象销毁时取消所有等待 |

### 10.2 线程状态编码

异常唤醒原因编码在线程状态中（`thread_t.status`），不增加额外字段：

```c
// thread.h
enum thread_state {
    THREAD_READY        = 0x4,
    THREAD_WAKEUP_SIGNAL = 0x1,  // 与 THREAD_READY 组合: 0x5
    THREAD_WAKEUP_FORCE  = 0x8,  // 与 THREAD_READY 组合: 0xC
};
```

所有已有的状态位检查（如 `status & THREAD_SUSPEND`、`status & THREAD_READY`）不受新增位影响，调度器不读取状态位，仅通过 `sched_t` 调度。

### 10.3 API 说明

```c
/* 信号唤醒：向线程发送信号 */
bool_t thread_signal_wakeup(thread_t *th);
// 返回: TRUE=需调度, FALSE=线程未处于 SUSPEND 状态

/* 强制唤醒：强制唤醒线程 */
bool_t thread_force_wakeup(thread_t *th);
// 返回: TRUE=需调度, FALSE=线程未处于 SUSPEND 状态
```

- 可在线程或 ISR 上下文中安全调用
- 调用者根据返回值决定是否需要 `thread_schedule()`
- `__thread_wakeup_common` 公因子统一处理：摘除等待队列、停定时器、设置状态、加回就绪队列

### 10.4 `schedule_timeout` 返回值

```c
mword_t schedule_timeout(umword_t ticks);
// > 0        : 剩余 tick 数（正常唤醒）
// 0          : 超时到期
// -EINTR     : 被 thread_signal_wakeup 唤醒
// -ECANCELED : 被 thread_force_wakeup 唤醒
```

### 10.5 同步原语行为

信号量/互斥锁/消息队列的阻塞等待操作，在 `schedule_timeout` 返回负值时直接向调用者返回相同错误码，不做超时或成功路径判断：

```
sem_wait_timeout:
  wait_add_waiter_prio()
  ret = schedule_timeout(ticks)
  if ret < 0:
    slist_del(自身)
    return ret          ← -EINTR 或 -ECANCELED
  if count > 0: return 0
  ...
```

### 10.6 典型使用场景

#### 信号唤醒

```c
/* 线程 B 向线程 A 发送信号 */
thread_signal_wakeup(thread_a);

/* 线程 A 的 schedule_timeout 返回 -EINTR */
mword_t ret = schedule_timeout(100);
if (ret == -EINTR) {
    /* 被信号唤醒，决定重试或退出 */
} else if (ret == 0) {
    /* 超时 */
} else {
    /* 条件满足, ret = 剩余 tick */
}
```

#### 强制唤醒（线程死亡时取消等待）

```c
/* 线程 B 死亡前强制唤醒所有等待线程 A 资源的线程 */
thread_force_wakeup(thread_a);
/* thread_a 中 sem_wait / mutex_lock 返回 -ECANCELED */
```

### 10.7 与正常唤醒的对比

| 特性 | `wake_up` / `wake_up_all` | `thread_signal_wakeup` | `thread_force_wakeup` |
|------|--------------------------|------------------------|----------------------|
| 操作对象 | 等待队列 | 线程 | 线程 |
| 唤醒所有？ | `wake_up_all` | 需要逐个调用 | 需要逐个调用 |
| 返回码 | — | `-EINTR` | `-ECANCELED` |
| 典型用途 | 条件满足 | 打断等待 | 对象销毁/线程死亡 |

## 11. 相关文件索引

| 文件 | 角色 |
|------|------|
| `mkrtos_knl/inc/knl/wait.h` | 公共 API 声明 |
| `mkrtos_knl/src/knl/wait.c` | 实现（含 `__thread_wakeup_common` 公因子） |
| `mkrtos_knl/inc/knl/thread.h` | `thread_t` 中 sleep_timer/blocking_wq/timeout_node 字段、异常唤醒状态常量 |
| `mkrtos_knl/inc/knl/timer.h` | `timer_t` 类型定义 |
| `mkrtos_knl/src/knl/timer.c` | 定时器实现（timer_start/stop/process_expired） |
| `mkrtos_knl/src/knl/mutex.c` | 互斥锁实现，依赖 schedule_timeout |
| `mkrtos_knl/arch/cortex-m/systick.c` | SysTick ISR，收集 bool_t 统一调度 |
| `mkrtos_knl/test/test_wait.c` | 测试套件（15 个测试用例） |
