# 工作队列 (workqueue) 设计文档

## 1. 概述

workqueue 模块提供在内核线程上下文中**异步 / 延迟**执行工作的机制。每个 workqueue 拥有一个专用 worker 线程，按优先级降序处理提交的工作项。

核心文件：
- [workqueue.h](mkrtos_knl/inc/knl/workqueue.h) — 类型定义与公共 API
- [workqueue.c](mkrtos_knl/src/knl/workqueue.c) — 完整实现
- [test_workqueue.c](mkrtos_knl/test/test_workqueue.c) — 测试套件（25 个用例）

依赖模块：
- `kobject` — 内核对象管理（动态创建的 workqueue 注册到全局对象列表）
- `timer` — 延迟工作到期触发（SysTick ISR 回调）
- `wait` — worker 阻塞 / 唤醒，flush 等待
- `thread` — worker 线程创建与管理
- `cpulock` — 关中断并发保护

## 2. 设计目标

1. **延迟执行**：支持"立即执行"和"延迟 N tick 后执行"两种模式
2. **优先级调度**：工作项按优先级降序执行，同优先级 FIFO
3. **ISR 安全**：提供 `_from_isr` 变体，可在中断上下文中提交工作
4. **同步原语**：提供 `flush_workqueue` 等待所有已提交工作完成（溢出安全）
5. **双轨生命周期**：支持动态创建 (`workqueue_create`) 和静态初始化 (`workqueue_init`)
6. **零中断延迟**：worker 执行工作函数时开中断，不长时间关中断

## 3. 架构分层

```
┌──────────────────────────────────────────────────────┐
│                     用户代码                           │
│  work_item_init / schedule_work / schedule_delayed    │
│  cancel_work / flush_workqueue / workqueue_{create,destroy,init,deinit} │
└────────────────────────┬─────────────────────────────┘
                         │
┌────────────────────────┴─────────────────────────────┐
│              workqueue 模块 (workqueue.c)              │
│                                                       │
│  ┌─────────────┐  ┌──────────────┐  ┌─────────────┐  │
│  │ pending_list │  │ delayed_list │  │   worker    │  │
│  │ (优先队列)    │  │ (跟踪列表)    │  │   thread    │  │
│  └──────┬───────┘  └──────┬───────┘  └──────┬──────┘  │
│         │                 │                  │         │
│         ▼                 ▼                  ▼         │
│  priority-sorted    timer_t 到期        while-loop    │
│  insertion         ISR 移入 pending     process +     │
│                                         sleep/wake    │
└────────────────────────┬─────────────────────────────┘
                         │
┌────────────────────────┴─────────────────────────────┐
│                   内核基础设施                           │
│  timer (延迟回调) / wait (阻塞唤醒) / thread (线程)     │
│  kobject (对象管理) / slist (链表) / cpulock (并发)     │
└──────────────────────────────────────────────────────┘
```

## 4. 核心数据结构

### 4.1 `work_item_t` — 工作项

```c
// workqueue.h
typedef struct work_item {
    slist_head_t node;               // 链表节点（在 pending_list 或 delayed_list 中）
    struct workqueue *wq;            // 所属 workqueue（提交时设置）
    void (*func)(struct work_item *work); // 工作函数
    enum work_state state;           // 当前状态
    int prio;                        // 优先级（值越大越优先，同优先级 FIFO）
    timer_t delay_timer;             // 延迟定时器（仅 DELAYED 状态使用）
} work_item_t;
```

**状态机**：

```
                    schedule_work()
  IDLE ─────────────────────────────► PENDING
   ▲                                   │  │
   │  work completes                   │  │ cancel_work()
   │                                   │  ▼
   │                                   │  IDLE (back)
   │                                   │
   │              schedule_delayed()   ▼
   └──────────────────────────────── DELAYED
                                       │  │
   timer fires (ISR) ──────────────────┘  │ cancel_work()
   moves to PENDING                        ▼
                                          IDLE (back)

   PENDING ──► worker dequeues ──► RUNNING
                                         │
   RUNNING ─── work->func() returns ────► IDLE
                (or destroy/deinit sets CANCELLED)
```

- `prio` 字段：数值越大越优先。`pending_list_add_sorted()` 将高优先级工作插入队首方向。
- `delay_timer`：仅在 `WORK_STATE_DELAYED` 时激活。回调在 SysTick ISR 中将工作移入 `pending_list`。
- 调用者嵌入使用：`container_of(work, my_struct, work_field)` 获取外层结构体。

### 4.2 `workqueue_t` — 工作队列

```c
// workqueue.h
typedef struct workqueue {
    kobject_t kobj;              // 内核对象（首成员，动态创建时注册到 kobj_list）
    slist_head_t pending_list;   // 待执行工作（按优先级降序排列）
    slist_head_t delayed_list;   // 延迟等待链表（仅用于跟踪，无序）
    thread_t *worker;            // 专用 worker 线程
    wait_queue_t worker_wq;      // worker 空闲时阻塞于此
    size_t submit_seq;           // 提交序列号（每次 schedule 递增）
    size_t complete_seq;         // 完成序列号（每次完成/取消递增）
    wait_queue_t flush_wq;       // flush 等待者阻塞于此
    bool_t destroyed;            // 销毁哨兵（worker 检测后退出）
    bool_t worker_exited;        // worker 已退出（销毁同步用）
    bool_t is_static;            // 静态初始化标记（deinit 不释放内存）
} workqueue_t;
```

**序列号屏障 (`submit_seq` / `complete_seq`)**：

flush_workqueue 的核心机制。调用 flush 时快照 `submit_seq` 作为目标值 `target`，然后阻塞直到 `complete_seq >= target`（使用回绕安全的 `seq_not_reached` 比较）。

| 操作 | submit_seq | complete_seq |
|------|-----------|-------------|
| schedule_work | ++ | — |
| schedule_delayed_work | ++ | — |
| work 执行完毕 | — | ++ |
| cancel_work 成功 | — | ++ |
| destroy/deinit | — | ++ (每个被取消的 work) |

关键设计：取消的工作也递增 `complete_seq`，避免 flush 永久阻塞。

## 5. API 参考

### 5.1 工作项初始化

```c
void work_item_init(work_item_t *work, void (*func)(work_item_t *work), int prio);
```

- 必须在任何 schedule/cancel 操作前调用
- `func`: 工作函数，在 worker 线程上下文中执行（开中断环境）
- `prio`: 优先级，0 为默认，数值越大越优先

### 5.2 动态创建 / 销毁

```c
workqueue_t *workqueue_create(const char *name, int worker_prio, size_t stack_size);
void workqueue_destroy(workqueue_t *wq);
```

- `name`: 调试名称（最多 3 字符，存入 `kobj.dbg.name`）
- `worker_prio`: worker 线程优先级（0 = 最低，与 idle 同级）
- `stack_size`: worker 线程栈大小（字节）
- 通过 `kmem_alloc` 分配 workqueue 结构体，注册到 `kobject_list`
- destroy 取消所有 pending/delayed 工作，等待 worker 退出后释放内存

### 5.3 静态初始化 / 反初始化

```c
int workqueue_init(workqueue_t *wq, const char *name, int worker_prio, size_t stack_size);
void workqueue_deinit(workqueue_t *wq);
```

- 调用者提供 `workqueue_t` 结构体内存（如 `static workqueue_t my_wq`）
- worker 线程仍动态创建（`thread_create_run`）
- 不注册到 `kobject_list`，不通过 kobject 释放内存
- 用法示例：

```c
static workqueue_t my_wq;
workqueue_init(&my_wq, "my", 2, 1024);
// ... 使用 ...
workqueue_deinit(&my_wq);
```

### 5.4 提交工作（线程上下文）

```c
int schedule_work(workqueue_t *wq, work_item_t *work);
int schedule_delayed_work(workqueue_t *wq, work_item_t *work, umword_t delay_ticks);
```

- `schedule_work`: 按优先级降序插入 pending_list，唤醒 worker
- `schedule_delayed_work`: 启动内部 timer_t，到期后 ISR 中移入 pending_list
- `delay_ticks`: 系统 tick 数，使用 `time_ms_to_ticks(ms)` 从毫秒转换
- 若 worker 优先级高于当前线程，`schedule_work` 内部调用 `thread_schedule()` 进行直接上下文切换

### 5.5 提交工作（ISR 上下文）

```c
int schedule_work_from_isr(workqueue_t *wq, work_item_t *work);
int schedule_delayed_work_from_isr(workqueue_t *wq, work_item_t *work, umword_t delay_ticks);
```

- `schedule_work_from_isr`: 使用 `thread_schedule_defer()` 延迟调度
- `schedule_delayed_work_from_isr`: 延迟工作仅启动定时器，不触发上下文切换，天然 ISR 安全

### 5.6 取消工作

```c
int cancel_work(work_item_t *work);
```

| 当前状态 | 行为 | 返回值 |
|----------|------|--------|
| `WORK_STATE_IDLE` | 无操作 | `-EALREADY` |
| `WORK_STATE_PENDING` | 从 pending_list 移除，恢复 IDLE | `0` |
| `WORK_STATE_DELAYED` | `timer_stop` + 从 delayed_list 移除，恢复 IDLE | `0` |
| `WORK_STATE_RUNNING` | 无法取消 | `-EBUSY` |
| `WORK_STATE_CANCELLED` | 无操作 | `-EALREADY` |

### 5.7 等待完成

```c
void flush_workqueue(workqueue_t *wq);
```

- 阻塞直到本次调用前提交的所有工作（包括延迟工作）都已完成或取消
- 使用回绕安全的 `seq_not_reached()` 比较，正确处理 32 位溢出
- **限制**：不能从 idle 线程等待延迟工作（见 §7 已知限制）

### 5.8 错误码

| 返回值 | 含义 |
|--------|------|
| `0` | 成功 |
| `NULL` | `workqueue_create` 内存分配失败 |
| `-ENOMEM` (12) | `workqueue_init` 线程创建失败 |
| `-EBUSY` (16) | 工作已提交 / 正在运行 |
| `-EIDRM` (43) | workqueue 已销毁 |
| `-EALREADY` (114) | 工作已空闲 / 已取消 |

## 6. 内部实现细节

### 6.1 优先级插入算法

```c
static void pending_list_add_sorted(slist_head_t *head, work_item_t *work)
{
    work_item_t *entry;
    slist_foreach(entry, head, node)
    {
        if (work->prio > entry->prio)
        {
            slist_add(entry->node.prev, &work->node); // 插入到第一个低优先级项之前
            return;
        }
    }
    slist_add_append(head, &work->node); // 优先级最低或队空 → 追加尾部
}
```

复杂度 O(n)，n 为当前 pending_list 长度。对于嵌入式 RTOS 场景（通常 n ≤ 数十），线性遍历足够。

### 6.2 worker 线程主循环

```
loop:
  cpulock_lock()
  if destroyed → signal exit, break

  while pending_list not empty:
      dequeue first (highest prio) work
      work->state = RUNNING
      cpulock_set(status)           // 开中断
      work->func(work)              // 执行（可被 ISR 抢占）
      cpulock_lock()                // 关中断
      work->state = IDLE
      complete_seq++
      wake_up_all(flush_wq)         // 通知 flush 等待者

  if not destroyed:
      add self to worker_wq
      schedule_timeout(0)           // 永久阻塞（被 schedule_work 唤醒）

  cpulock_set(status)
```

关键设计：
- 执行 `work->func()` 期间开中断，不长时间关中断
- 优先处理 pending_list 中所有工作后才阻塞（避免忙等/饥饿）
- 永久阻塞（`schedule_timeout(0)`），只被 `wake_up` 唤醒

### 6.3 延迟工作定时器回调（ISR 上下文）

```c
static bool_t delayed_work_timer_cb(timer_t *tmr, void *arg)
{
    work_item_t *work = container_of(tmr, work_item_t, delay_timer);
    workqueue_t *wq = work->wq;

    if (work->state != WORK_STATE_DELAYED)  // 已被 cancel_work 取消
        return FALSE;

    slist_del(&work->node);                 // 从 delayed_list 移除
    work->state = WORK_STATE_PENDING;
    pending_list_add_sorted(&wq->pending_list, work); // 按优先级移入 pending_list

    return wake_up(&wq->worker_wq);         // 唤醒 worker（ISR 安全）
}
```

- 回调在 SysTick ISR 中执行（关中断环境）
- `timer_stop` 已由 `cancel_work` 调用时，`state != DELAYED` 守卫防止双重处理
- 使用 `pending_list_add_sorted` 保持优先级顺序
- 返回值由 `timer_process_expired` 收集，ISR 末尾统一做上下文切换

### 6.4 销毁同步协议

```
destroy/deinit 侧:
  cpulock_lock()
  destroyed = TRUE
  取消所有 pending_list 中的工作 → CANCELLED
  取消所有 delayed_list 中的工作 → CANCELLED (timer_stop 安全)
  wake_up(worker_wq)      // 唤醒 worker
  wake_up_all(flush_wq)   // 唤醒 flush 等待者
  while (!worker_exited):
      add to flush_wq, schedule_timeout(0)  // 阻塞等待
  cpulock_set(status)

worker 侧:
  cpulock_lock()
  if destroyed:
      worker_exited = TRUE
      wake_up_all(flush_wq)  // 通知销毁者
      break                  // 退出循环，线程函数返回
```

### 6.5 溢出安全的序列号比较

```c
static inline bool_t seq_not_reached(size_t a, size_t b)
{
    return (int)(a - b) < 0;  // 将有符号差值用于回绕判断
}
```

原理：将无符号差值转为有符号整数。只要两个序列号的实际间隔不超过 `INT_MAX`（在途工作数远小于此值），即可正确判断先后关系。

## 7. 已知限制

### 7.1 flush_workqueue 不能从 idle 等待延迟工作

延迟工作未到期时，worker 阻塞在 `worker_wq` 上（就绪队列仅剩 idle）。若 idle 再调用 `flush_workqueue` → `schedule_timeout(0)` 阻塞自身，则就绪队列为空，触发 `scheduler.c:170 assert(0)`。

**规避方案**：从 idle 线程等待延迟工作时使用自旋模式：

```c
schedule_delayed_work(wq, &work, time_ms_to_ticks(100));
while (!g_work_done_flag) {
    sti();
    __asm__ volatile("wfi" ::: "memory");
}
```

PENDING 工作不受此限制（worker 被 `wake_up` 置为 READY 后才 block，flush 时 worker 可被调度）。

### 7.2 同一 work_item 不能从自身回调中重新提交

回调执行时 `work->state == WORK_STATE_RUNNING`，`schedule_work` 检查后返回 `-EBUSY`。如需链式执行，使用**不同**的 `work_item`。

### 7.3 单 worker 线程

每个 workqueue 只有一个 worker 线程。长时间运行的工作函数会阻塞同队列中的其他工作。对于需要并行处理的场景，创建多个 workqueue。

### 7.4 无抢占式工作取消

`cancel_work` 对 `RUNNING` 状态返回 `-EBUSY`。不支持强制中断正在执行的工作函数。

## 8. 使用示例

### 8.1 基本模式

```c
struct my_work {
    work_item_t work;
    int data;
};

void my_func(work_item_t *w) {
    struct my_work *mw = container_of(w, struct my_work, work);
    // 处理 mw->data ...
}

void example(void) {
    workqueue_t *wq = workqueue_create("wq", 2, 1024);

    struct my_work mw;
    work_item_init(&mw.work, my_func, 0);  // 默认优先级
    mw.data = 42;

    schedule_work(wq, &mw.work);
    flush_workqueue(wq);

    workqueue_destroy(wq);
}
```

### 8.2 优先级使用

```c
// 高优先级日志刷新
work_item_init(&log_flush.work, log_flush_func, 10);
// 低优先级统计汇总
work_item_init(&stats.work, stats_func, 0);

schedule_work(wq, &stats.work);    // 先提交，低优先级
schedule_work(wq, &log_flush.work); // 后提交，高优先级 → 先执行
```

### 8.3 延迟工作（ticks 精度）

```c
work_item_init(&work, timeout_handler, 0);
// 延迟 100ms（假设 CONFIG_SYS_SCHE_HZ = 1000）
schedule_delayed_work(wq, &work, time_ms_to_ticks(100));
```

### 8.4 ISR 中提交

```c
void uart_isr(void) {
    // 将数据处理推迟到线程上下文
    schedule_work_from_isr(uart_wq, &parse_work);
    // 或延迟处理
    schedule_delayed_work_from_isr(uart_wq, &deferred_work, time_ms_to_ticks(10));
}
```

### 8.5 静态初始化

```c
static workqueue_t bg_wq;

void init(void) {
    workqueue_init(&bg_wq, "bg", 1, 2048);
}

void cleanup(void) {
    workqueue_deinit(&bg_wq);  // 取消所有 pending，停止 worker
}
```

### 8.6 链式提交（回调中提交其他工作）

```c
work_item_t step[3];

void step_cb(work_item_t *w) {
    int i = (int)(umword_t)w->delay_timer.arg;
    if (i + 1 < 3)
        schedule_work(wq, &step[i + 1]);  // 提交下一个
}

// 启动链：step[0]→step[1]→step[2]
for (int i = 0; i < 3; i++) {
    work_item_init(&step[i], step_cb, 0);
    step[i].delay_timer.arg = (void *)(umword_t)i;
}
schedule_work(wq, &step[0]);
flush_workqueue(wq);
```

## 9. 设计决策

| 决策 | 选择 | 理由 |
|------|------|------|
| 优先级排序 | 按 prio 降序，同 prio FIFO | `wait_add_waiter_prio` 同款算法，O(n) 线性插入 |
| 延迟工作 | 每个 work_item 内嵌 timer_t | 简单直接，无需管理排序的定时器列表 |
| flush 机制 | 序列号屏障 + 回绕安全比较 | 无需额外分配 flush 工作项，处理取消语义 |
| worker 执行时开中断 | `cpulock_set` 释放锁 | 避免长时间关中断，降低 ISR 延迟 |
| 销毁同步 | `worker_exited` 标志 + 阻塞等待 | 防止 `kmem_free(wq)` 后 worker 访问野指针 |
| ISR 调度 | `thread_schedule_defer` | 避免在 ISR 中直接上下文切换 |
| 精度 | tick（非 ms） | 与系统调度粒度一致，透明且精确 |

## 10. 测试覆盖

25 个测试用例，覆盖层级如下：

```
┌─ 生命周期 ────────────────────────────────────┐
│ create/destroy  static_init/deinit             │
│ static_deinit_with_pending                     │
├─ 基本提交 ────────────────────────────────────┤
│ basic  same_prio_fifo  priority_ordering       │
├─ 延迟工作 ────────────────────────────────────┤
│ delayed_work  delayed_work_zero_ticks          │
├─ 取消 ────────────────────────────────────────┤
│ cancel_pending  cancel_delayed  cancel_running │
│ cancel_idle  cancel_completed                  │
├─ flush ───────────────────────────────────────┤
│ flush_pending  flush_delayed  flush_immediate  │
│ seq_overflow_safety                            │
├─ 错误路径 ────────────────────────────────────┤
│ schedule_ebusy  schedule_on_destroyed          │
├─ ISR ─────────────────────────────────────────┤
│ schedule_from_isr                              │
├─ 回调间重入 ──────────────────────────────────┤
│ work_resubmits_self (chain)                    │
├─ 多 wq 并发 ──────────────────────────────────┤
│ multiple_workqueues                            │
├─ 压力测试 ────────────────────────────────────┤
│ producer_consumer (100×5)                      │
└────────────────────────────────────────────────┘
```
