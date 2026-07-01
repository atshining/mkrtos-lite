# mkrtos-lite POSIX 信号机制设计文档

## 整体架构

信号机制是标准 POSIX 进程间异步通知机制，用于向进程发送事件通知（如 SIGINT 中断、SIGKILL 强制终止、SIGUSR1 用户自定义信号等）。

```
用户态     signal API (signal.h / src/signal/signal.c)
             ↓ __syscall(SVC #128)
内核态     4 个系统调用 (74-77) + task_t/thread_t 扩展 + signal_deliver_pending()
             ↓
硬件       ARM Cortex-M, PSP 硬件帧改写, sigreturn 蹦床
```

通过 `CONFIG_SIGNAL` Kconfig 选项控制，默认关闭。

---

## 一、内核修改

### 1.1 task_t 新增字段

| 字段 | 类型 | 用途 |
|------|------|------|
| `sig_pending` | `uint32_t` | 待处理信号位图，bit 1-31 对应信号号 |
| `sig_handlers[32]` | `void (*[32])(int)` | 信号处理函数指针数组，idx=0 未使用。0=SIG_DFL, 1=SIG_IGN |
| `sig_restorer` | `void (*)(void)` | sigreturn 蹦床地址（用户态），所有信号共享 |

### 1.2 thread_t 新增字段

| 字段 | 类型 | 用途 |
|------|------|------|
| `sig_mask` | `uint32_t` | 每线程信号屏蔽字，bit 置 1 表示屏蔽 |
| `saved_signal_psp` | `uint32_t` | 信号递送时的用户 PSP 值 |
| `saved_signal_ef` | `entry_frame_t` | 信号递送时保存的完整上下文（r4-r11 + ef_hard, 16 字） |
| `current_signal` | `int` | 当前 handler 正在处理的信号号，-1 表示不在 handler 中 |

### 1.3 系统调用 (74-77)

| 编号 | 宏 | 功能 |
|------|-----|------|
| 74 | `SYSCALL_KILL` | 向进程发送信号 (arg0=pid, arg1=sig) |
| 75 | `SYSCALL_SIGACTION` | 设置/获取信号处理动作 (arg0=sig, arg1=act*, arg2=oact*) |
| 76 | `SYSCALL_SIGPROCMASK` | 操作线程信号屏蔽字 (arg0=how, arg1=set, arg2=oset*) |
| 77 | `SYSCALL_SIGRETURN` | 从信号 handler 返回，恢复被中断的上下文 |

### 1.4 struct sigaction（内核与用户态共享）

```c
struct sigaction {
    void (*sa_handler)(int);   // 信号处理函数 / SIG_DFL(0) / SIG_IGN(1)
    int sa_flags;              // 标志位 (SA_RESTART 等)
    void (*sa_restorer)(void); // sigreturn 蹦床地址（用户态设置）
};
```

### 1.5 信号递送检查点

在 `syscall_entry()` 末尾，`deferred_cb` 之后、`in_syscall = 0` 之前插入：

```c
#if IS_ENABLED(CONFIG_SIGNAL)
    if (cur && cur->tk && cur->current_signal < 0) {
        signal_deliver_pending(cur, cur->tk, entry);
    }
#endif
```

递送条件：有 pending 信号、不被屏蔽、不在 handler 中（`current_signal < 0`，避免嵌套）。

---

## 二、信号递送流程

### 2.1 完整路径

```
用户态 kill(pid, sig)
  │
  ├─ SVC #128 → syscall_entry()
  │   └─ sys_kill(entry)
  │       └─ signal_send(task, sig)
  │           ├─ task->sig_pending |= (1UL << sig)
  │           └─ 遍历 task->thread_list:
  │               └─ 对不屏蔽此信号的非空闲线程 → mk_thread_signal_wakeup(th)
  │
  ├─ syscall_entry() 尾部安全点
  │   └─ signal_deliver_pending(cur, task, entry)
  │       ├─ pending = task->sig_pending & ~cur->sig_mask
  │       ├─ __builtin_ffs(pending) → 找最低位信号号 sig
  │       ├─ handler = task->sig_handlers[sig]
  │       │
  │       ├─ [SIGKILL]  → mk_task_kill(task)  // 不可捕获
  │       ├─ [SIG_DFL]  → signal_is_fatal_default(sig) ? mk_task_kill : ignore
  │       ├─ [SIG_IGN]  → 清除 pending 位，返回
  │       │
  │       └─ [用户 handler]:
  │           1. 保存上下文:
  │              cur->saved_signal_ef = *entry
  │              cur->saved_signal_psp = arch_get_user_sp()
  │              cur->current_signal = sig
  │           2. 清除 pending 位
  │           3. cur->sig_mask |= (1UL << sig)  // handler 执行期间屏蔽
  │           4. 修改用户 PSP 硬件帧 (8 字):
  │              [0]=sig(r0) [5]=restorer(lr) [6]=handler(pc) [7]=0x01000000(xpsr)
  │           5. 同步修改 MSP entry_frame_t.ef_hard
  │
  ├─ syscall_ret_user
  │   ├─ STR r0 → PSP[0]     // 写入返回值
  │   ├─ LDM r4-r11           // 恢复 callee-saved 寄存器
  │   └─ BX LR → 硬件从 PSP 弹出 → 进入 handler(sig)
  │
  │   用户态 handler 执行...
  │
  ├─ handler return → BX LR → __sigreturn_trampoline
  │   └─ MOV r5, #77; SVC #128
  │
  └─ sys_sigreturn(entry)
      ├─ 恢复 PSP 硬件帧 (从 saved_signal_ef.ef_hard)
      ├─ *entry = saved_signal_ef         // 恢复 r4-r11 + ef_hard
      ├─ arch_set_user_sp(saved_signal_psp) // 恢复 PSP
      ├─ cur->sig_mask &= ~(1UL << sig)   // 解除屏蔽
      ├─ cur->current_signal = -1
      └─ return saved_r0  // 原系统调用返回值
```

### 2.2 对阻塞线程的信号唤醒

```
信号唤醒流:
  sys_kill → signal_send → mk_thread_signal_wakeup(th)
    → mk_schedule_timeout_ns 返回 -EINTR
      → IPC handler (sem_wait/等) 返回 -EINTR
        → syscall_entry 写入 -EINTR 到 ef_hard.rg0[0]
          → signal_deliver_pending 递送 handler 或保留 -EINTR
```

- 若有用户 handler：handler 运行，sigreturn 恢复原 r0 (= -EINTR)，用户得到 -EINTR
- 若 SIG_DFL（终止）：mk_task_kill，不返回用户态
- 若 SIG_IGN：保留 -EINTR 返回用户态

### 2.3 syscall_ret_user 的 PSP/MSP 帧关系

关键理解：`syscall_ret_user` 仅使用 MSP entry_frame_t 中的两部分：
- `ef_hard.rg0[0]` — 系统调用返回值，写入 PSP[0]
- `regs[8]` — 通过 LDMFD 恢复 r4-r11

其余寄存器（r1-r3, r12, lr, pc, xpsr）由硬件异常返回从 **PSP 栈帧** 弹出。
因此信号递送必须同时修改 PSP 硬件帧（在用户栈上）和 MSP entry_frame_t（在内核栈上）。

---

## 三、用户态 API

### 3.1 接口一览

| 函数 | 说明 |
|------|------|
| `kill(pid, sig)` | 向进程发送信号，pid=0 表示自身 |
| `signal(sig, handler)` | 简化接口，内部调用 sigaction |
| `sigaction(sig, act, oact)` | 设置/获取信号处理动作 |
| `sigprocmask(how, set, oset)` | 操作线程信号屏蔽字 |
| `sigemptyset/sigfillset/sigaddset/sigdelset/sigismember` | 信号集操作 |

### 3.2 __sigreturn_trampoline

```c
__attribute__((naked)) void __sigreturn_trampoline(void)
{
    __asm__ __volatile__(
        "mov r5, %[nr]\n"    // r5 = SYSCALL_SIGRETURN
        "svc #128\n"         // 进入内核
        "b .\n"              // 不应到达
        : : [nr] "i" (SYSCALL_SIGRETURN) : "memory"
    );
}
```

`signal()` 封装自动将 `act.sa_restorer` 设为此函数地址。

### 3.3 信号常量

| 信号 | 值 | 说明 |
|------|-----|------|
| SIGHUP | 1 | 终端挂起 |
| SIGINT | 2 | 中断 (Ctrl+C) |
| SIGQUIT | 3 | 退出 (Ctrl+\) |
| SIGILL | 4 | 非法指令 |
| SIGABRT | 6 | abort() |
| SIGFPE | 8 | 浮点异常 |
| SIGKILL | 9 | **强制终止（不可捕获/忽略）** |
| SIGUSR1 | 10 | 用户自定义 1 |
| SIGSEGV | 11 | 段错误 |
| SIGUSR2 | 12 | 用户自定义 2 |
| SIGPIPE | 13 | 管道破裂 |
| SIGALRM | 14 | 定时器超时 |
| SIGTERM | 15 | 终止 |
| SIGCHLD | 17 | 子进程状态改变 |
| SIGCONT | 18 | 继续执行 |
| SIGSTOP | 19 | **停止（不可捕获/忽略，嵌入式忽略）** |

---

## 四、信号默认动作

### 终止进程 (Terminate)

SIGHUP(1), SIGINT(2), SIGQUIT(3), SIGILL(4), SIGABRT(6), SIGFPE(8), SIGKILL(9), SIGSEGV(11), SIGBUS(7), SIGPIPE(13), SIGALRM(14), SIGTERM(15), SIGUSR1(10), SIGUSR2(12), SIGSYS(31)

调用 `mk_task_kill(task)` 终止进程中所有线程。

### 忽略 (Ignore)

SIGCHLD(17), SIGURG(23), SIGWINCH(28), SIGCONT(18), SIGTSTP(20), SIGTTIN(21), SIGTTOU(22)

清除 pending 位，不做其他处理。

### 不可覆盖

SIGKILL(9)：始终终止进程，sigaction 无法修改其 handler。

---

## 五、内存开销

| 对象 | 字段 | 大小 |
|------|------|------|
| task_t | sig_pending | 4 B |
| task_t | sig_handlers[32] | 128 B |
| task_t | sig_restorer | 4 B |
| **task_t 合计** | | **~136 B** |
| thread_t | sig_mask | 4 B |
| thread_t | saved_signal_psp | 4 B |
| thread_t | saved_signal_ef (16 字) | 64 B |
| thread_t | current_signal | 4 B |
| **thread_t 合计** | | **~76 B** |

`MK_SYS_PID_MAX=16` 时最多 ~2.2KB + 线程数 × 76B。

---

## 六、关键文件

| 文件 | 说明 |
|------|------|
| `mkrtos_knl/Kconfig` | `CONFIG_SIGNAL` 配置项 |
| `mkrtos_knl/inc/knl/signal.h` | 内核信号 API + `struct sigaction` |
| `mkrtos_knl/inc/knl/task.h` | task_t 信号字段 |
| `mkrtos_knl/inc/knl/thread.h` | thread_t 信号字段 |
| `mkrtos_knl/inc/sys/syscall_nr.h` | SYSCALL_KILL/SIGACTION/SIGPROCMASK/SIGRETURN (74-77) |
| `mkrtos_knl/src/knl/signal.c` | `signal_send()` + `signal_deliver_pending()` |
| `mkrtos_knl/src/knl/syscalls.c` | 4 个 syscall handler + syscall_entry 递送钩子 |
| `mkrtos_knl/src/knl/task.c` | task_init_inner 初始化 |
| `mkrtos_knl/src/knl/thread.c` | thread_init_inner 初始化 |
| `mkrtos_user/inc/signal.h` | 用户态完整 API 声明 |
| `mkrtos_user/inc/syscall.h` | SYS_kill 等别名 |
| `mkrtos_user/src/signal/signal.c` | kill/sigaction/sigprocmask/__sigreturn_trampoline |
| `mkrtos_user/CMakeLists.txt` | 引入 signal 模块 |

---

## 七、技术债务

### 7.1 SA_RESTART 未实现

**问题**: 被信号中断的阻塞系统调用始终返回 `-EINTR`，不自动重启。

**影响**: 应用程序需自行处理 `EINTR` 并重试 `read`/`write`/`sem_wait` 等调用。

**修复方向**: 在 `sigaction.sa_flags` 中支持 `SA_RESTART`，在特定系统调用的 `syscall_entry` 返回路径中检测此标志并自动重试。

### 7.2 SA_SIGINFO 未实现

**问题**: handler 仅接受 `void handler(int sig)` 单参数，不支持三参数 `siginfo_t` 形式。无法获取发送者 PID 和附加数据。

**影响**: 无法区分同一信号的多个发送源，缺少上下文信息。

**修复方向**: 在 `mk_thread_t` 中添加 `siginfo_t` 字段，`signal_deliver_pending` 填充，通过 `SA_SIGINFO` 标志选择三参数 handler。

### 7.3 信号排队未实现

**问题**: 同一信号多次发送仅记录一次（位图覆盖），不区分发送次数。

**影响**: 快速连续发送同一信号可能被合并为一次递送。符合标准 POSIX 信号的"至少一次"语义，但不同于实时信号的排队语义。

**修复方向**: 实现实时信号时需添加信号队列数据结构。

### 7.4 SIGSTOP/SIGCONT 作业控制

**问题**: 嵌入式 RTOS 无 shell 作业控制需求，SIGSTOP(19) 不可被 sigaction 覆盖但默认动作为忽略。

**影响**: 无实际影响，作业控制在嵌入式环境不需要。

**修复方向**: 若需要，SIGSTOP 需在调度器中添加 `MK_THREAD_STOPPED` 状态，SIGCONT 恢复调度。

### 7.5 无备用信号栈 (sigaltstack)

**问题**: handler 直接使用被中断线程的当前用户栈运行。

**影响**: 若用户栈空间不足，handler 调用可能导致栈溢出。

**修复方向**: 添加 `stack_t` 到 `mk_thread_t`，递送时切换到备用栈。

### 7.6 未实现的高级信号 API

**问题**: 缺少 `sigqueue()`、`sigtimedwait()`、`sigwaitinfo()`、`sigpending()`、`sigpause()`、`sigsuspend()` 等接口。

**影响**: 仅覆盖核心 POSIX 信号子集。

**修复方向**: 按需添加对应系统调用号和 handler。

### 7.7 非 syscall 路径递送

**问题**: 信号递送仅在 syscall 返回路径触发。若线程长时间纯计算不调用系统调用，pending 信号无法递送。

**影响**: 纯计算线程的信号递送延迟可能很长。

**修复方向**: 在 SysTick 或 PendSV 中添加 pending 信号检查（需注意不允许在内核态上下文中递送信号）。

---

## 八、验证方式

```bash
# 1. 开启 CONFIG_SIGNAL
cd build && echo "CONFIG_SIGNAL=y" >> .config

# 2. 编译
cmake -G Ninja ../ && ninja

# 3. 在 QEMU 上运行测试
# 测试场景:
#  - kill(getpid(), SIGUSR1) 自发送信号 → handler 被调用 → sigreturn 正常返回
#  - SIGKILL 不可被 sigaction 修改
#  - sigprocmask 屏蔽后 kill 不触发，解除屏蔽后触发
#  - 信号 handler 中 r0 返回值正确
#  - 多线程场景：信号发给 task，选择不屏蔽信号的线程递送
```
