# mkrtos-lite pthread 实现设计文档

## 整体架构

pthread 层构建在内核线程和同步原语之上，分为三层：

```
用户态     pthread API (pthread.h / src/pthread/*.c)
             ↓ __syscall(SVC #128)
内核态     6 个新系统调用 (65-72) + thread_t 扩展 + mutex 递归
             ↓
硬件       ARM Cortex-M3/4/7, MPU 隔离, SVC #128
```

---

## 一、内核修改

### 1.1 thread_t 新增字段

| 字段 | 类型 | 用途 |
|------|------|------|
| `pthread_ptr` | `void *` | 用户态 `pthread_internal_t*`，`schde_to()` 写入 TLS 槽 |
| `join_sem` | `void *` | join 信号量指针 (NULL=未初始化/detached) |
| `detachstate` | `int : 1` | 0=JOINABLE, 1=DETACHED |
| `cancel_requested` | `umword_t : 1` | pthread_cancel 请求标志 |

### 1.2 mutex 递归支持

```c
typedef struct mutex {
    kobject_t kobj;
    thread_t *holder;
    slist_head_t wait_list;
    int saved_prio;
    int lock_count;   // 递归锁计数 (0=unlocked, >=1=加锁次数)
    int type;         // MUTEX_NORMAL=0, MUTEX_RECURSIVE=1, MUTEX_ERRORCHECK=2
} mutex_t;
```

- **NORMAL**: 重入返回 `-EDEADLK`
- **RECURSIVE**: 同一线程可多次加锁, `lock_count` 递增进 `unlock` 递减
- 向后兼容: `mutex_create()` 默认 NORMAL, arg0=type 可选

### 1.3 系统调用 (65-72)

| 编号 | 宏 | 功能 |
|------|-----|------|
| 65 | `SYSCALL_THREAD_JOIN` | 等待目标线程退出 (arg0=tid, arg1/2=timeout_ns lo/hi) |
| 66 | `SYSCALL_THREAD_DETACH` | 分离线程, 释放 join_sem |
| 67 | `SYSCALL_THREAD_SELF` | 返回当前线程 tid |
| 68 | `SYSCALL_TLS_SET_PTHREAD` | 设置 pthread_ptr (arg0=tid, arg1=ptr) |
| 69 | `SYSCALL_TLS_GET_PTHREAD` | 获取 pthread_ptr (arg0=tid) |
| 70 | `SYSCALL_THREAD_CANCEL` | 取消请求: 设 flag + force_wake |
| 71 | `SYSCALL_THREAD_SET_PRIO` | 设置优先级 (arg0=tid, arg1=prio) |
| 72 | `SYSCALL_TLS_REGISTER_SLOT` | 注册 TLS 槽地址 (arg0=用户态地址) |

### 1.4 线程生命周期

```
pthread_create                    pthread_exit/thread_exit
     │                                    │
     ▼                                    ▼
sys_thread_create                  sys_thread_exit
  │ th->pthread_ptr = arg            │ thread_delete(self)
  │ th->join_sem = sem_create(0,1)   │
  │ thread_run(th)                   ▼
  ▼                            thread_release
用户态 ◄──                          │ sem_post(join_sem)  ← 唤醒 joiner
                                     │ mutex_cleanup      ← 释放持有的 mutex
pthread_join                        │ kmem_free_align     ← 回收资源
  │ sys_thread_join                  ▼
  │ sem_wait(join_sem) ← 阻塞
  │ 被 post 唤醒
  ▼
读取 exit_value → free(stack) → free(internal)
```

### 1.5 TLS 共享槽

```
启动: start.c → __pthread_ensure_init()
        → SYS_tls_register_slot(&__tls_header)  // 注册 BSS 变量地址给内核
        → SYS_tls_set_pthread(0, &g_main_internal) // 主线程 pthread_ptr

创建线程: sys_thread_create
        → th->pthread_ptr = arg  // arg = pthread_internal_t*

上下文切换: schde_to()
        → if (pthread_ptr && tls_header_addr)
            slot[1] = next_th->pthread_ptr  // 写用户态 __tls_header

读取: __pthread_self_internal()
        → 快速路径: 读 __tls_header.pthread_ptr (零 syscall)
        → 慢路径: SYS_tls_get_pthread(0) (syscall 兜底)
```

---

## 二、用户态 pthread 库

### 2.1 文件结构

```
mkrtos_user/
  inc/pthread.h             公共 API (类型, 常量, 函数声明)
  src/pthread/
    pthread_impl.h          内部类型 + 共享函数声明
    pthread.c               线程生命周期 + 惰性初始化 + TLS 槽 + detached 回收
    pthread_mutex.c         mutex 包装器 (NORMAL/RECURSIVE/ERRORCHECK)
    pthread_cond.c          cond 包装器 (wait/timedwait/signal/broadcast)
    pthread_rwlock.c        rwlock 包装器 (rdlock/wrlock/trylock)
    pthread_key.c           key create/delete/setspecific/getspecific
    pthread_once.c          pthread_once (复用 g_init_mutex_handle)
    pthread_attr.c          attr init/destroy/set*/get*
    pthread_barrier.c       barrier init/destroy/wait (纯用户态)
    pthread_cancel.c        cancel/setcancelstate/testcancel/cleanup_push_pop
  src/crt/
    errno.c                 每线程 errno (TLS 槽 → pthread_internal_t.errno_val)
    start.c                 CRT 入口, 调用 __pthread_ensure_init()
```

### 2.2 关键数据结构

```c
// 每线程内部结构 (权威定义在 pthread_impl.h)
typedef struct pthread_internal {
    unsigned magic;                         // PTHREAD_INTERNAL_MAGIC 防野指针
    void  *(*start)(void *);               // 入口函数
    void   *arg;                            // 入口参数
    void   *exit_value;                     // pthread_exit 返回值
    void   *stack;                          // 用户栈底
    size_t  stack_size;
    int     tid;
    int     detachstate;
    int     errno_val;                      // 每线程 errno
    void   *key_values[PTHREAD_KEYS_MAX];   // pthread_key 值
    int     stack_owned;                    // 堆分配标记
    int     cancel_state;                   // ENABLE/DISABLE
    int     cancel_type;                    // DEFERRED/ASYNCHRONOUS
    int     cancel_requested;
    struct _pthread_cleanup_buffer *cleanup_stack;
} pthread_internal_t;

// TLS 共享槽 (用户态 BSS 变量, 内核 PendSV 中写入)
typedef struct {
    void *tls_block;      // Phase 2: __thread 编译器 TLS
    void *pthread_ptr;    // 当前线程 pthread_internal_t*
} tls_header_t;

// 同步对象类型 (薄封装内核 handle)
typedef struct { int handle; int type; } pthread_mutex_t;  // -2=待惰性初始化
typedef struct { int handle; } pthread_cond_t;
typedef struct { int handle; } pthread_rwlock_t;
typedef int pthread_t;        // 即内核 tid
typedef int pthread_key_t;
```

### 2.3 惰性初始化

```
PTHREAD_MUTEX_INITIALIZER { -2, 0 }  → 首次 lock 时自动 mutex_create()
PTHREAD_COND_INITIALIZER  { -2 }     → 首次 wait 时自动 condvar_create()
PTHREAD_RWLOCK_INITIALIZER { -2 }    → 首次 rdlock 时自动 rwlock_create()

全局初始化锁 g_init_mutex_handle (RECURSIVE):
  __pthread_ensure_init() 在 start.c 调用一次
  所有惰性初始化受此锁保护 (double-check 模式)
```

### 2.4 主线程支持

```
start.c → __pthread_ensure_init()
  → 创建 g_main_internal (静态分配)
  → SYS_tls_set_pthread(0, &g_main_internal)
  → g_thread_table[tid] = &g_main_internal

主线程从此支持:
  pthread_setspecific / pthread_getspecific ✓
  pthread_cleanup_push / pthread_pop ✓
  pthread_exit (cleanup + destructor) ✓
  errno 隔离 ✓
```

### 2.5 detached 线程回收

```
detached 线程退出:
  pthread_exit → __pthread_cleanup_list_add(self) → thread_exit()

回收时机:
  pthread_create 开头 → __pthread_reap_detached()
    → 遍历清理链表
    → sys_thread_join(node->tid, 0, 0)  // timeout=0
    → 若返回 0 (已死) → free(stack) + free(internal)

双重释放防护:
  join/reap 前检查 g_thread_table[tid] 是否已清空
  主线程 g_main_internal 不 free (静态分配)
```

### 2.6 pthread_cancel

```
pthread_cancel(tid):
  1. 写用户态 target->cancel_requested = 1
  2. syscall SYS_thread_cancel → 设内核 flag + force_wake

取消点 (阻塞操作):
  pthread_join, pthread_cond_wait, pthread_cond_timedwait
  返回 -ECANCELED → __pthread_testcancel_check()
    → 检查 cancel_state == ENABLE && cancel_requested
    → 执行 cleanup stack (LIFO)
    → 执行 key destructor
    → pthread_exit(PTHREAD_CANCELED)

取消状态: PTHREAD_CANCEL_ENABLE / PTHREAD_CANCEL_DISABLE
取消类型: PTHREAD_CANCEL_DEFERRED (ASYNCHRONOUS 设值但不生效)
```

---

## 三、同步原语映射

| pthread API | 内核 syscall | 说明 |
|-------------|-------------|------|
| `pthread_mutex_lock` | `SYS_mutex_lock_ns` | WAIT_FOREVER |
| `pthread_mutex_trylock` | `SYS_mutex_trylock` | |
| `pthread_mutex_unlock` | `SYS_mutex_unlock` | |
| `pthread_mutex_destroy` | `SYS_mutex_destroy` | |
| `pthread_cond_wait` | `SYS_condvar_wait` | 含取消点循环 |
| `pthread_cond_timedwait` | `SYS_condvar_wait` | ns 超时 |
| `pthread_cond_signal` | `SYS_condvar_signal` | |
| `pthread_cond_broadcast` | `SYS_condvar_broadcast` | |
| `pthread_rwlock_rdlock` | `SYS_rwlock_read_lock` | |
| `pthread_rwlock_wrlock` | `SYS_rwlock_write_lock` | |
| `pthread_rwlock_unlock` | try write→read fallback | errno==EPERM 时回退读锁 |

---

## 四、测试覆盖 (22 项)

| 测试 | 功能 |
|------|------|
| `test_pthread_create_join` | 创建/join/返回值 |
| `test_pthread_self_equal` | pthread_self/equal |
| `test_pthread_detach` | 分离线程生命周期 |
| `test_pthread_mutex_normal` | 非递归锁 + 惰性初始化 |
| `test_pthread_mutex_recursive` | 递归锁 |
| `test_pthread_attr_stacksize` | 属性 setstacksize |
| `test_pthread_mutex_contention` | 3 线程竞争 (3000 次 lock/unlock) |
| `test_pthread_cond_signal` | condvar signal 唤醒 |
| `test_pthread_rwlock_basic` | 读写锁基本操作 |
| `test_pthread_key` | key create/set/get/delete + destructor |
| `test_pthread_once` | 4 线程竞争 init 只执行一次 |
| `test_pthread_barrier` | barrier 3 线程同步 |
| `test_pthread_errno_isolation` | 每线程 errno 隔离 |
| `test_pthread_cancel_cleanup` | cancel + cleanup_push/pop |
| `test_pthread_attr_priority` | 优先级设置 |
| `test_pthread_key_main` | 主线程 key 操作 |
| `test_pthread_cleanup_pop0` | cleanup_pop(0) 不执行 |
| `test_pthread_cancel_disabled` | cancel 禁用阻止取消 |
| `test_pthread_rwlock_try` | trywrlock 持有/读锁下 |
| `test_pthread_cond_timedwait` | cond timedwait 超时 |
| `test_pthread_attr_stackaddr` | 用户提供静态栈 |
| `test_pthread_mutex_recycle` | destroy 后 reinit |

---

## 五、已知限制

| 项 | 说明 |
|-----|------|
| TLS 共享槽写入 | 代码就绪, `sched_arch.c:#if 0` 控制; 开启后 QEMU 下内核写入成功但用户态读不到, 需 JTAG 排查 |
| `__thread` 编译器 TLS | Phase 2, 需 link.lds + CRT + 重定位 |
| pthread_cancel ASYNCHRONOUS | 仅 DEFERRED 生效 |
| barrier 重复使用 | 需 generation counter |
| pthread_attr 调度策略 | 仅优先级, 无 SCHED_FIFO/RR |
