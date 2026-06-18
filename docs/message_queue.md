# message_queue 模块 — 环形 FIFO 消息队列设计文档

## 1. 概述

消息队列模块提供线程间（以及 ISR→线程）的**定长数据传递**机制。v0.4 版本从固定槽位内存池 + 双向链表彻底重构为**环形 FIFO**，消除每消息 12 字节头部开销，每个槽位仅存储 `msg_size` 字节数据。

核心文件：
- [message_queue.h](../mkrtos_knl/inc/knl/message_queue.h) — 结构体定义与公共 API
- [message_queue.c](../mkrtos_knl/src/knl/message_queue.c) — 环形 FIFO 实现
- [wait.h](../mkrtos_knl/inc/knl/wait.h) — 等待队列与超时机制
- [slist.h](../mkrtos_knl/inc/lib/slist.h) — 循环双向链表（等待队列用）

## 2. 设计目标

1. **零消息头开销**：槽位仅存储数据本身，无链表节点、无长度字段、无对齐填充。
2. **环形 FIFO**：head/tail 双索引实现 O(1) 收发，无链表遍历。
3. **定长消息**：创建时固定 `msg_size`（必须 > 0），收发始终为 `msg_size` 字节。变长需求由应用层自行在 payload 内编码。
4. **阻塞 + 超时**：发送方满阻塞/超时，接收方空阻塞/超时，等待队列按优先级降序排列。
5. **ISR 安全**：`mq_send_from_isr` 纯环形写入 + 延迟调度。
6. **零运行时分配**：创建时一次性分配环形缓冲区，运行时不分配/释放内存。

## 3. 核心数据结构

### 3.1 `message_queue_t` — 消息队列控制块

```c
typedef struct message_queue {
    kobject_t    kobj;              // 内核对象（锁、引用计数、类型标识）
    size_t       max_msgs;          // 逻辑最大消息数（0 = 仅受 capacity 限制）
    size_t       msg_count;         // 当前消息数，(size_t)-1 = 已销毁哨兵
    size_t       msg_size;          // 每条消息的固定字节数（必须 > 0）
    size_t       pool_size;         // 环形缓冲区总大小（字节）
    size_t       capacity;          // 物理容量 = pool_size / msg_size
    size_t       head;              // FIFO 读索引 [0, capacity)，指向下一条待读消息
    size_t       tail;              // FIFO 写索引 [0, capacity)，指向下一个可写槽位
    uint8_t     *pool;              // 环形缓冲区起始地址
    bool_t       pool_is_external;  // TRUE = mq_init 外部传入，FALSE = mq_create 内部分配
    slist_head_t recv_wait;         // 接收者等待队列（按线程优先级降序）
    slist_head_t send_wait;         // 发送者等待队列（按线程优先级降序）
} message_queue_t;
```

### 3.2 环形缓冲区内存布局

```
 pool ──► ┌──────────┬──────────┬──────────┬─────┬──────────┐
          │ slot[0]  │ slot[1]  │ slot[2]  │ ... │slot[cap-1]│
          └──────────┴──────────┴──────────┴─────┴──────────┘
          ▲ msg_size ▲          ▲          ▲     ▲
          │          │          │          │     │
          └──────────┴──────────┴──────────┴─────┘
                  capacity 个等大槽位，每槽位 msg_size 字节
```

**读写模型**：

```
               head (读)              tail (写)
                 │                      │
    ┌──┬──┬──┬──┬──┬──┬──┬──┐    ┌──┬──┬──┬──┬──┬──┬──┬──┐
    │D0│D1│D2│  │  │  │  │  │    │  │  │  │D3│D4│  │  │  │
    └──┴──┴──┴──┴──┴──┴──┴──┘    └──┴──┴──┴──┴──┴──┴──┴──┘
          ▲ 已占用  ▲ 空闲            ▲ 已占用  ▲ 空闲
    
    count == 0           → 空（此时 head == tail）
    count >= capacity    → 物理满（环形缓冲区写满一圈，head == tail）
    count >= max_msgs    → 逻辑满（head 与 tail 一般不相等）
```

### 3.3 满/空判定

| 状态 | 判定条件 |
|------|---------|
| 空 | `msg_count == 0` |
| 满（物理） | `msg_count >= capacity` |
| 满（逻辑） | `max_msgs > 0 && msg_count >= max_msgs` |

使用 `msg_count` 作为权威计数器，避免了传统环形缓冲区的"牺牲一格"方案。head 和 tail 在空队列时总是相等，不需要额外区分。

## 4. 核心 API 设计

### 4.1 创建与销毁

```c
/* 动态创建：内部分配结构体 + 环形缓冲区（max_msgs × msg_size） */
message_queue_t *mq_create(size_t max_msgs, size_t msg_size);
// max_msgs: 最大消息数（0 = 仅受物理容量限制）
// msg_size: 每条消息的固定字节数（必须 > 0）
// 返回 NULL 表示内存不足或 msg_size == 0

/* 静态初始化：外部传入环形缓冲区 */
void mq_init(message_queue_t *mq, void *pool, size_t pool_size,
             size_t max_msgs, size_t msg_size);
// pool:      外部提供的环形缓冲区
// pool_size: 缓冲区大小（字节），容量 = pool_size / msg_size
// 调用者负责 pool 生命周期，msg_size 必须 > 0 且 pool_size >= msg_size

/* 销毁 / 清理 */
void mq_destroy(message_queue_t *mq);   // mq_create 配对使用
void mq_deinit(message_queue_t *mq);    // mq_init 配对使用
```

### 4.2 发送 API（无 size 参数 — 始终拷贝 msg_size 字节）

```c
int mq_send(message_queue_t *mq, const void *data);                  // 阻塞，永久等待
int mq_send_timeout(mq, data, umword_t timeout_ms);                  // 阻塞，毫秒超时
int mq_send_timeout_ns(mq, data, uint64_t timeout_ns);               // 阻塞，纳秒超时
int mq_try_send(message_queue_t *mq, const void *data);              // 非阻塞
int mq_send_from_isr(message_queue_t *mq, const void *data);         // ISR 非阻塞
```

**返回值**：
| 值 | 含义 |
|----|------|
| `0` | 成功 |
| `-EAGAIN` | 队列满（仅非阻塞发送） |
| `-ETIMEDOUT` | 超时到期 |
| `-EIDRM` | 队列已销毁 |
| `-EINTR` / `-ECANCELED` | 异常唤醒 |

### 4.3 接收 API（无 buf_size 参数 — 始终返回 msg_size 字节）

```c
ssize_t mq_recv(message_queue_t *mq, void *buf);                     // 阻塞，永久等待
ssize_t mq_recv_timeout(mq, buf, umword_t timeout_ms);              // 阻塞，毫秒超时
ssize_t mq_recv_timeout_ns(mq, buf, uint64_t timeout_ns);           // 阻塞，纳秒超时
```

**返回值**：
| 值 | 含义 |
|----|------|
| `msg_size` (>0) | 成功，接收到的字节数恒为 msg_size |
| `-ETIMEDOUT` | 超时到期 |
| `-EIDRM` | 队列已销毁 |
| `-EINTR` / `-ECANCELED` | 异常唤醒 |

### 4.4 查询 API

```c
size_t mq_get_count(message_queue_t *mq);       // 当前消息数（销毁后返回 0）
size_t mq_get_free_slots(message_queue_t *mq);  // 空闲槽位数（受 max_msgs 和 capacity 约束）
```

## 5. 环形 FIFO 核心算法

### 5.1 发送流程 `mq_send_inner`

```
mq_send_inner(mq, data, timeout_ns):
  cpulock_lock()
  
  if msg_count == (size_t)-1 → return -EIDRM     // 销毁哨兵
  
  // 快速路径：队列未满
  if !mq_is_full(mq) → goto do_send
  
  // 慢速路径：队列满，阻塞等待
  wait_add_waiter_prio(&mq->send_wait, cur)       // 按优先级插入发送者等待队列
  ret = schedule_timeout_ns(timeout_ns)            // 挂起当前线程
  if ret < 0 → return ret                          // 异常唤醒
  
  if msg_count == (size_t)-1 → return -EIDRM
  if !mq_is_full(mq) → goto do_send                // 被接收者唤醒
  return -ETIMEDOUT                                // 超时

do_send:
  dst = pool + tail * msg_size
  memcpy(dst, data, msg_size)                     // 环形写入
  tail = (tail + 1) % capacity                     // 推进写索引
  msg_count++
  
  wait_wake_highest_prio(&mq->recv_wait, &nr)     // 唤醒一个最高优先级接收者
  cpulock_set()
  if nr → thread_schedule()
  return 0
```

### 5.2 接收流程 `mq_recv_inner`

```
mq_recv_inner(mq, buf, timeout_ns):
  cpulock_lock()
  
  if msg_count > 0 && msg_count != (size_t)-1 → goto do_recv  // 快速路径
  
  if msg_count == (size_t)-1 → return -EIDRM
  
  // 慢速路径：队列空，阻塞等待
  wait_add_waiter_prio(&mq->recv_wait, cur)       // 按优先级插入接收者等待队列
  ret = schedule_timeout_ns(timeout_ns)
  if ret < 0 → return ret
  
  if msg_count > 0 → goto do_recv                  // 被发送者唤醒
  return -ETIMEDOUT

do_recv:
  src = pool + head * msg_size
  memcpy(buf, src, msg_size)                      // 先拷贝数据
  head = (head + 1) % capacity                     // 再推进读索引
  msg_count--
  
  wait_wake_highest_prio(&mq->send_wait, &nr)     // 唤醒一个最高优先级发送者
  cpulock_set()
  if nr → thread_schedule()
  return msg_size                                  // 始终返回 msg_size
```

**关键设计决策**：`memcpy` 在更新 head 之前执行。ISR 发送者只写 tail 位置，与 head 不冲突；但若先推进 head 再拷贝，ISR 可能在此期间覆写该槽位。在单核 + cpulock 关闭中断的保护下，两者天然互斥，此顺序为防御性设计。

### 5.3 非阻塞发送 `mq_send_nonblock`

```
mq_send_nonblock(mq, data, from_isr):
  cpulock_lock()
  if msg_count == (size_t)-1 → return -EIDRM
  if mq_is_full(mq) → return -EAGAIN              // 不等待，立即返回
  
  // 环形写入（同 do_send）
  dst = pool + tail * msg_size
  memcpy(dst, data, msg_size)
  tail = (tail + 1) % capacity
  msg_count++
  
  wait_wake_highest_prio(&mq->recv_wait, &nr)
  cpulock_set()
  
  if nr:
    if from_isr → thread_schedule_defer()          // ISR: 延迟调度
    else → thread_schedule()                       // 线程: 立即调度
  return 0
```

## 6. 等待队列与优先级

### 6.1 按优先级排序的等待

`wait_add_waiter_prio(head, th)` 将等待线程按优先级**降序**插入链表：

```
recv_wait / send_wait:
  head → [prio=10] → [prio=8] → [prio=5] → [prio=3] → head
         最高优先级                          最低优先级
```

唤醒时 `wait_wake_highest_prio(head, &nr)` 始终从链表头部取出最高优先级线程，有效防止优先级反转。

### 6.2 消息 FIFO 顺序

等待队列的有序性与消息本身的 FIFO 顺序是**两个独立维度**：

- **消息顺序**：严格按照发送时间顺序（tail 递增方向），由环形缓冲区的 head/tail 保证
- **等待顺序**：多个阻塞在同一队列上的发送者/接收者，高优先级线程优先被唤醒

这意味着当队列满时有多个发送者阻塞，最高优先级的发送者先被唤醒——但先发送的消息仍然是先入队的。

## 7. 并发安全分析

### 7.1 cpulock 保护区间

所有公共 API 在 `cpulock_lock() / cpulock_set()` 保护下操作内部状态。cpulock 是关中断级别的全局 CPU 锁，保证单核独占访问：

| 操作 | 保护的关键状态 |
|------|--------------|
| 发送（阻塞/非阻塞） | tail, msg_count, recv_wait, send_wait |
| 接收（阻塞） | head, msg_count, recv_wait, send_wait |
| mq_deinit | head, tail, msg_count（哨兵）, recv_wait, send_wait |
| mq_get_count / mq_get_free_slots | msg_count |

### 7.2 ISR → 线程并发

典型场景：ISR 调用 `mq_send_from_isr` 写入 tail，线程调用 `mq_recv` 读取 head。

```
ISR (mq_send_from_isr):              线程 (mq_recv):
══════════════════════                ════════════════
cpulock_lock()                       cpulock_lock()
  // 写 tail，读 msg_count               // 读 head，读 msg_count
  dst = pool + tail * msg_size          src = pool + head * msg_size
  memcpy(dst, data, msg_size)           memcpy(buf, src, msg_size)
  tail = (tail + 1) % capacity          head = (head + 1) % capacity
  msg_count++                           msg_count--
cpulock_set()                        cpulock_set()
```

**安全保证**：
1. tail 仅由发送方修改，head 仅由接收方修改 → 无写-写竞争
2. 单核 + cpulock 关闭中断 → ISR 无法在 cpulock 区间内抢占线程
3. msg_count 由双方修改，但在 cpulock 下原子操作 → 无数据竞争

### 7.3 销毁哨兵机制

`mq_deinit` 将 `msg_count` 设为 `(size_t)-1`。此后所有收发操作在 cpulock 内检测到此值即返回 `-EIDRM`：

```
线程 A (mq_recv):              线程 B (mq_destroy):
══════════════                  ══════════════
cpulock_lock()
// msg_count == 0 → 加入等待队列
schedule_timeout_ns() → 挂起
                                mq_deinit():
                                  cpulock_lock()
                                  wake recv_wait 全部唤醒
                                  msg_count = (size_t)-1  ← 哨兵
                                  cpulock_set()
// 被唤醒
cpulock 重新获取
if msg_count == (size_t)-1 → return -EIDRM
```

## 8. 生命周期示意

### 8.1 动态创建 → 使用 → 销毁

```
mq_create(10, 32)
  │
  ├── kmem_alloc(sizeof(message_queue_t))
  ├── kmem_alloc(10 × 32) = 320 字节环形缓冲区
  └── mq_init(mq, pool, 320, 10, 32)
        ├── kobject_init()
        ├── capacity = 320/32 = 10
        ├── head = tail = 0, msg_count = 0
        └── slist_init 等待队列

... 收发操作 ...

mq_destroy(mq)
  ├── mq_deinit(mq)
  │     ├── 唤醒所有 recv_wait 线程（返回 -EIDRM）
  │     ├── 唤醒所有 send_wait 线程（返回 -EIDRM）
  │     ├── head = tail = 0
  │     └── msg_count = (size_t)-1  ← 哨兵
  └── kobject_list_remove → mq_release
        ├── kmem_free(mq->pool)
        └── kmem_free(mq)
```

### 8.2 静态初始化 → 使用 → 清理

```
uint8_t pool[5 × 16];
message_queue_t mq;

mq_init(&mq, pool, sizeof(pool), 5, 16)
  ├── kobject_init()
  ├── capacity = 80/16 = 5
  ├── pool_is_external = TRUE       ← 标记外部内存
  └── head = tail = 0

... 收发操作 ...

mq_deinit(&mq)
  ├── 唤醒所有等待者
  ├── head = tail = 0
  └── msg_count = (size_t)-1
  // 注意：pool 不释放（调用者管理）
```

### 8.3 生产者-消费者交互

```
生产者线程                      环形缓冲区              消费者线程
════════                        ════════               ════════
mq_send(data1) ──► tail=1, cnt=1                      mq_recv → 返回 msg_size
mq_send(data2) ──► tail=2, cnt=2                      mq_recv → 返回 msg_size
mq_send(data3) ──► tail=3, cnt=3
mq_send(data4)   // 队列满，阻塞                    mq_recv → head=4, cnt=3
                  // 被 mq_recv 唤醒                   // 唤醒生产者
                  tail=4, cnt=4 → 发送成功
```

## 9. ISR 使用模式

典型 ISR→线程通信场景（UART 接收）：

```
/* 初始化 */
#define RX_MSG_SIZE  1
#define RX_MAX_MSGS  128
static message_queue_t uart_rx_mq;
static uint8_t uart_rx_mq_pool[RX_MAX_MSGS * RX_MSG_SIZE];   // 仅 128 字节

mq_init(&uart_rx_mq, uart_rx_mq_pool, sizeof(uart_rx_mq_pool),
        RX_MAX_MSGS, RX_MSG_SIZE);

/* ISR */
void UART_IRQHandler(void)
{
    if (USART_GetFlagStatus(USART1, USART_FLAG_RXNE) != RESET) {
        uint8_t ch = (uint8_t)USART_ReceiveData(USART1);
        mq_send_from_isr(&uart_rx_mq, &ch);   // ISR 安全，非阻塞
        // -EAGAIN 时静默丢弃（环形缓冲区满）
    }
}

/* 线程 */
int uart_read(void *priv, uint8_t *buf, size_t len, int flags)
{
    if (flags & O_NONBLOCK) {
        // 非阻塞：轮询读取
        size_t count = 0;
        while (count < len) {
            if (mq_recv_timeout_ns(&uart_rx_mq, buf + count, 1) <= 0)
                break;
            count++;
        }
        return (int)count;
    }
    // 阻塞：等待首字节，然后批量读取
    ssize_t ret = mq_recv(&uart_rx_mq, buf);
    if (ret < 0) return (int)ret;
    ...
}
```

## 10. v0.3 → v0.4 设计变更对照

| 方面 | v0.3（固定槽位池 + 链表） | v0.4（环形 FIFO） |
|------|--------------------------|-------------------|
| **消息头部** | 12 字节（node 8B + size 4B） | 0 字节 |
| **槽位大小** | `MQ_SLOT_SIZE(msg) = align4(12 + msg)` | `msg_size` |
| **空闲管理** | `free_list` 双向链表 | head/tail 索引 |
| **消息管理** | `msg_list` 双向链表 | 环形缓冲区（隐式顺序） |
| **分配/释放** | `pool_alloc()` / `pool_free()` O(1) | 索引推进 O(1) |
| **send 参数** | `mq_send(mq, data, size)` | `mq_send(mq, data)` — 固定 msg_size |
| **recv 参数** | `mq_recv(mq, buf, buf_size)` | `mq_recv(mq, buf)` — 固定 msg_size |
| **recv 返回值** | 实际消息大小（可能 < buf_size） | 始终 msg_size |
| **截断** | 支持（buf_size < 消息大小时截断拷贝） | 不存在 |
| **-EMSGSIZE** | send 超限时返回 | 不存在 |
| **msg_size=0** | 允许 | 不允许，返回 NULL / 静默失败 |
| **UART 池大小** | 2048 字节（128 × 16） | 128 字节（128 × 1） |

## 11. 限制与约束

| 约束 | 说明 |
|------|------|
| **定长消息** | 同一队列所有消息均为 `msg_size` 字节。变长需求由应用层在 payload 内自行编码 |
| **msg_size > 0** | 零字节消息无意义，`mq_create(N, 0)` 返回 NULL |
| **无对齐保证** | 槽位地址 = `pool + i * msg_size`。奇数 msg_size 可能产生非对齐访问。建议使用 `sizeof(struct)` 或 4 的倍数 |
| **取模开销** | 每次收发执行 `% capacity`。无硬件除法器的 MCU 上可能较慢。未来可优化为 2 的幂容量 + 位与操作 |
| **caller 责任** | send 的 data 必须指向 >= msg_size 字节；recv 的 buf 必须 >= msg_size 字节。无运行时越界检测 |

## 12. 相关文件索引

| 文件 | 角色 |
|------|------|
| `mkrtos_knl/inc/knl/message_queue.h` | 公共 API 声明、数据结构定义 |
| `mkrtos_knl/src/knl/message_queue.c` | 环形 FIFO 实现（509 行） |
| `mkrtos_knl/inc/knl/wait.h` | `wait_add_waiter_prio` / `wait_wake_highest_prio` 声明 |
| `mkrtos_knl/inc/knl/kobject.h` | 内核对象基类（kobject_t）、`MESSAGE_QUEUE_KOBJ_TYPE` |
| `mkrtos_knl/inc/lib/slist.h` | 双向循环链表（等待队列使用） |
| `mkrtos_knl/src/drv/uart.c` | ISR→线程使用示例（UART 驱动） |
| `mkrtos_knl/test/test_mq.c` | 测试套件（14 个测试用例） |
| `mkrtos_knl/src/knl/wait.c` | `schedule_timeout_ns` 超时实现 |
