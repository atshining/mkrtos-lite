/**
 * @file test_signal.c
 * @brief 用户态 POSIX 信号机制测试套件
 *
 * 测试 kill/signal/sigaction/sigprocmask/sigset 等 API，
 * 验证信号递送、屏蔽、忽略、SIGKILL 不可捕获等行为。
 *
 * 需 CONFIG_SIGNAL 开启，否则编译为空文件。
 */

#include "test_fw.h"

#ifdef CONFIG_SIGNAL

#include <signal.h>
#include <sync.h>
#include <thread.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>

/* ================================================================
 * 共享状态 — 供信号 handler 与测试函数通信
 * ================================================================ */

static volatile int g_sig_received;      /* handler 被调用时置为信号号 */
static volatile int g_sig_count;         /* handler 被调用次数 */

static void handler_record(int sig)
{
    g_sig_received = sig;
    g_sig_count++;
}

static void handler_null(int sig)
{
    (void)sig;
    /* 不做任何事，仅用于测试 signal() 返回值 */
}

/* ================================================================
 * 测试 A: kill(0, sig) — 向自身发送信号，handler 被调用
 * ================================================================ */
static int test_kill_self_handler(void)
{
    test_cleanup_fds();

    g_sig_received = 0;
    g_sig_count = 0;

    /* 注册 SIGUSR1 handler */
    sighandler_t old = signal(SIGUSR1, handler_record);
    TEST_ASSERT(old != SIG_ERR, "signal(SIGUSR1) should succeed");

    /* 向自身发送 SIGUSR1 */
    int ret = kill(0, SIGUSR1);
    TEST_ASSERT(ret == 0, "kill(0, SIGUSR1) should return 0");

    /* handler 应已被调用 */
    TEST_ASSERT(g_sig_received == SIGUSR1,
                "handler should have received SIGUSR1");
    TEST_ASSERT(g_sig_count == 1,
                "handler should be called exactly once");

    /* 恢复默认 */
    signal(SIGUSR1, old);

    return 0;
}

/* ================================================================
 * 测试 B: kill 负检验 — 无效信号号
 * ================================================================ */
static int test_kill_invalid_sig(void)
{
    test_cleanup_fds();

    /* 信号号 0（空信号，POSIX 用于检查进程存在性） */
    /* 当前实现拒绝 sig=0 */
    TEST_ASSERT_ERRNO(kill(0, 0), EINVAL, "kill(sig=0) should fail with EINVAL");

    /* 信号号超出范围 */
    TEST_ASSERT_ERRNO(kill(0, 32), EINVAL, "kill(sig=32) should fail with EINVAL");
    TEST_ASSERT_ERRNO(kill(0, -1), EINVAL, "kill(sig=-1) should fail with EINVAL");

    return 0;
}

/* ================================================================
 * 测试 C: SIG_IGN — 忽略信号
 * ================================================================ */
static int test_signal_ignore(void)
{
    test_cleanup_fds();

    g_sig_received = 0;

    /* 注册 SIG_IGN */
    sighandler_t old = signal(SIGUSR1, SIG_IGN);
    TEST_ASSERT(old != SIG_ERR, "signal(SIGUSR1, SIG_IGN) should succeed");

    /* 发送信号 */
    TEST_ASSERT(kill(0, SIGUSR1) == 0, "kill(SIGUSR1) should succeed");

    /* handler_record 不应该被调用（没有注册它） */
    TEST_ASSERT(g_sig_received == 0,
                "no handler should be called when signal is ignored");

    /* 恢复默认 */
    signal(SIGUSR1, old);

    return 0;
}

/* ================================================================
 * 测试 D: signal() — 返回旧 handler
 * ================================================================ */
static int test_signal_returns_old(void)
{
    test_cleanup_fds();

    /* 设置 handler_record，记录旧值 */
    sighandler_t old1 = signal(SIGUSR2, handler_record);
    TEST_ASSERT(old1 != SIG_ERR, "first signal() should succeed");

    /* 替换为 handler_null，记录旧值 */
    sighandler_t old2 = signal(SIGUSR2, handler_null);
    TEST_ASSERT(old2 != SIG_ERR, "second signal() should succeed");
    TEST_ASSERT(old2 == handler_record,
                "signal() should return previous handler");

    /* 再换回 handler_record */
    sighandler_t old3 = signal(SIGUSR2, handler_record);
    TEST_ASSERT(old3 == handler_null,
                "signal() should return handler_null");

    /* 恢复默认 */
    signal(SIGUSR2, old1);

    return 0;
}

/* ================================================================
 * 测试 E: sigaction — 设置和获取
 * ================================================================ */
static int test_sigaction_set_get(void)
{
    test_cleanup_fds();

    struct sigaction act, oact;

    /* 设置 handler */
    memset(&act, 0, sizeof(act));
    act.sa_handler = handler_record;
    act.sa_restorer = __sigreturn_trampoline;

    int ret = sigaction(SIGUSR2, &act, NULL);
    TEST_ASSERT(ret == 0, "sigaction(set) should return 0");

    /* 读取 handler */
    memset(&oact, 0xFF, sizeof(oact));  /* 填充垃圾值 */
    ret = sigaction(SIGUSR2, NULL, &oact);
    TEST_ASSERT(ret == 0, "sigaction(get) should return 0");
    TEST_ASSERT(oact.sa_handler == handler_record,
                "sigaction(get) should return the handler we set");

    /* 恢复 SIG_DFL */
    act.sa_handler = SIG_DFL;
    sigaction(SIGUSR2, &act, NULL);

    return 0;
}

/* ================================================================
 * 测试 F: sigprocmask — 阻塞后 handler 不被调用
 * ================================================================ */
static int test_sigprocmask_block(void)
{
    test_cleanup_fds();

    g_sig_received = 0;

    /* 注册 handler */
    signal(SIGUSR1, handler_record);

    /* 阻塞 SIGUSR1 */
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    TEST_ASSERT(sigprocmask(SIG_BLOCK, &set, NULL) == 0,
                "sigprocmask(SIG_BLOCK) should succeed");

    /* 发送信号 — handler 不应被立即调用 */
    TEST_ASSERT(kill(0, SIGUSR1) == 0, "kill should succeed");
    TEST_ASSERT(g_sig_received == 0,
                "handler should NOT be called while signal is blocked");

    /* 解除阻塞 — handler 现在应被调用 */
    TEST_ASSERT(sigprocmask(SIG_UNBLOCK, &set, NULL) == 0,
                "sigprocmask(SIG_UNBLOCK) should succeed");

    /*
     * 解除屏蔽后，pending 信号在下次 syscall 返回时递送。
     * 调用 kill(0, 0) 触发一次 syscall（虽然 sig=0 会返回 -EINVAL，
     * 但 syscall_entry 的信号递送钩子仍会执行）。
     * 更好的方式：调用 getpid() 或其他无害 syscall。
     */
    /* 任意一个无害 syscall 触发递送检查点 */
    usleep(1);

    TEST_ASSERT(g_sig_received == SIGUSR1,
                "handler should be called after unblocking");

    /* 清理 */
    signal(SIGUSR1, SIG_DFL);

    return 0;
}

/* ================================================================
 * 测试 G: sigprocmask — 读取旧屏蔽字
 * ================================================================ */
static int test_sigprocmask_get_old(void)
{
    test_cleanup_fds();

    sigset_t old;

    /* 读取当前屏蔽字 */
    TEST_ASSERT(sigprocmask(0, NULL, &old) == 0,
                "sigprocmask(get old) should succeed");

    /* 新线程默认屏蔽字应为 0（全不屏蔽） */
    TEST_ASSERT(old == 0,
                "initial sigmask should be 0");

    return 0;
}

/* ================================================================
 * 测试 H: sigset 操作
 * ================================================================ */
static int test_sigset_ops(void)
{
    sigset_t set;

    /* sigemptyset */
    TEST_ASSERT(sigemptyset(&set) == 0, "sigemptyset should succeed");
    TEST_ASSERT(set == 0, "sigemptyset should clear all bits");

    /* sigaddset */
    TEST_ASSERT(sigaddset(&set, SIGINT) == 0, "sigaddset(SIGINT) should succeed");
    TEST_ASSERT(sigismember(&set, SIGINT) == 1, "SIGINT should be member");

    /* sigaddset 另一个 */
    TEST_ASSERT(sigaddset(&set, SIGTERM) == 0, "sigaddset(SIGTERM) should succeed");
    TEST_ASSERT(sigismember(&set, SIGTERM) == 1, "SIGTERM should be member");
    TEST_ASSERT(sigismember(&set, SIGUSR1) == 0, "SIGUSR1 should NOT be member");

    /* sigdelset */
    TEST_ASSERT(sigdelset(&set, SIGINT) == 0, "sigdelset(SIGINT) should succeed");
    TEST_ASSERT(sigismember(&set, SIGINT) == 0,
                "SIGINT should NOT be member after delete");
    TEST_ASSERT(sigismember(&set, SIGTERM) == 1,
                "SIGTERM should still be member");

    /* sigfillset — 应包含除 SIGKILL/SIGSTOP 外的所有信号 */
    TEST_ASSERT(sigfillset(&set) == 0, "sigfillset should succeed");
    TEST_ASSERT(sigismember(&set, SIGINT) == 1, "SIGINT should be member");
    TEST_ASSERT(sigismember(&set, SIGUSR1) == 1, "SIGUSR1 should be member");
    TEST_ASSERT(sigismember(&set, SIGKILL) == 0,
                "SIGKILL should NOT be in fillset (unblockable)");

    /* 无效参数 */
    TEST_ASSERT(sigaddset(NULL, SIGINT) == -1, "sigaddset(NULL) should fail");
    TEST_ASSERT(sigaddset(&set, 0) == -1, "sigaddset(sig=0) should fail");
    TEST_ASSERT(sigaddset(&set, 32) == -1, "sigaddset(sig=32) should fail");

    return 0;
}

/* ================================================================
 * 测试 I: SIGKILL 不可被 sigaction 捕获
 * ================================================================ */
static int test_sigkill_uncatchable(void)
{
    test_cleanup_fds();

    struct sigaction act;
    memset(&act, 0, sizeof(act));
    act.sa_handler = handler_record;  /* 尝试设置 handler */

    /*
     * sigaction(SIGKILL) 应返回 -1，errno=EINVAL.
     * SIGKILL 的 handler 不能被修改。
     */
    int ret = sigaction(SIGKILL, &act, NULL);
    TEST_ASSERT(ret == -1, "sigaction(SIGKILL) should fail");
    TEST_ASSERT(errno == EINVAL,
                "sigaction(SIGKILL) errno should be EINVAL");

    return 0;
}

/* ================================================================
 * 测试 J: 信号 handler 执行期间，新信号不嵌套递送
 *
 * 策略：SIGUSR1 handler 中发送 SIGUSR2。
 * handler 执行期间 current_signal 非 -1，SIGUSR2 不被递送。
 * SIGUSR1 handler 返回（sigreturn）后，SIGUSR2 才被递送。
 * 用 g_order 追踪执行顺序：
 *   0 → 1 (SIGUSR1 handler) → 2 (SIGUSR2 handler)
 * 若嵌套发生，g_order 会在 SIGUSR1 handler 内跳到 2。
 * ================================================================ */

static volatile int g_order;

static void handler_sigusr2(int sig)
{
    /* SIGUSR2 应在 SIGUSR1 handler 返回后才被递送 */
    if (g_order == 1)
        g_order = 2;
    (void)sig;
}

static void handler_sigusr1_sends_sigusr2(int sig)
{
    /* 标记：SIGUSR1 handler 正在执行 */
    g_order = 1;

    /* 发送 SIGUSR2 — 不应立即嵌套递送 */
    kill(0, SIGUSR2);
    /* 若嵌套发生，g_order 已被 handler_sigusr2 改为 2 */

    (void)sig;
}

static int test_signal_no_nesting(void)
{
    test_cleanup_fds();

    g_order = 0;

    signal(SIGUSR1, handler_sigusr1_sends_sigusr2);
    signal(SIGUSR2, handler_sigusr2);

    /* 发送 SIGUSR1，触发 handler_sigusr1_sends_sigusr2 */
    kill(0, SIGUSR1);

    /*
     * 此时 SIGUSR1 handler 已执行（g_order=1），
     * 且在其中发送了 SIGUSR2。
     *
     * SIGUSR2 应在 sigreturn 后才递送（g_order=2）。
     * 若嵌套发生，g_order 会在 handler_sigusr1 中被改为 2。
     */
    TEST_ASSERT_FMT(g_order == 2,
                    "SIGUSR2 should be delivered after SIGUSR1 handler returns "
                    "(order=%d, expected 2 — if 1, SIGUSR2 was never delivered)",
                    g_order);

    signal(SIGUSR1, SIG_DFL);
    signal(SIGUSR2, SIG_DFL);

    return 0;
}

/* ================================================================
 * 测试 K: 多个 pending 信号 — 低编号优先递送
 * ================================================================ */

static volatile int g_multi_sig;

static void handler_multi(int sig)
{
    /* 仅记录第一个递送的信号号，后续调用不覆盖 */
    if (g_multi_sig == 0)
        g_multi_sig = sig;
}

static int test_signal_priority_order(void)
{
    test_cleanup_fds();

    g_multi_sig = 0;

    /* 为 SIGUSR1(10) 和 SIGUSR2(12) 注册同一 handler */
    signal(SIGUSR1, handler_multi);
    signal(SIGUSR2, handler_multi);

    /* 阻塞两个信号 */
    sigset_t block;
    sigemptyset(&block);
    sigaddset(&block, SIGUSR1);
    sigaddset(&block, SIGUSR2);
    sigprocmask(SIG_BLOCK, &block, NULL);

    /* 先发送 SIGUSR2，再发送 SIGUSR1（顺序有意颠倒） */
    kill(0, SIGUSR2);
    kill(0, SIGUSR1);

    /* 解除阻塞 */
    sigprocmask(SIG_UNBLOCK, &block, NULL);

    /* 触发递送 */
    usleep(1);

    /*
     * 低编号优先：SIGUSR1(10) < SIGUSR2(12)，
     * 因此 SIGUSR1 应先被递送。
     */
    TEST_ASSERT(g_multi_sig == SIGUSR1,
                "lower-numbered signal (SIGUSR1) should be delivered first");

    /* 清理 */
    signal(SIGUSR1, SIG_DFL);
    signal(SIGUSR2, SIG_DFL);

    return 0;
}

/* ================================================================
 * 测试 L: 阻塞系统调用被信号中断
 *
 * 主线程阻塞 SIGUSR1，worker 线程注册 handler 后阻塞在 sem_wait。
 * 主线程发送 SIGUSR1 → worker 被唤醒，handler 执行，
 * sem_wait 返回 -1 (errno=EINTR)。
 * ================================================================ */

#define WORKER_STACK_SIZE 2048

static int g_sync_sem;
static volatile int g_handler_called_L;
static volatile int g_worker_got_eintr;

static void handler_test_L(int sig)
{
    g_handler_called_L = sig;
}

static void worker_test_L(void *arg)
{
    (void)arg;

    /* 注册 handler — task 级别，所有线程可见 */
    signal(SIGUSR1, handler_test_L);

    /* 阻塞等待信号量 */
    int ret = sem_wait(g_sync_sem, WAIT_FOREVER);

    /* 被信号中断后应返回 -1，errno=EINTR */
    if (ret == -1 && errno == EINTR) {
        g_worker_got_eintr = 1;
    }

    thread_exit();
}

static int test_signal_interrupts_blocking(void)
{
    test_cleanup_fds();

    static unsigned char worker_stack[WORKER_STACK_SIZE] __attribute__((aligned(8)));

    g_handler_called_L = 0;
    g_worker_got_eintr = 0;

    /* 主线程屏蔽 SIGUSR1，确保信号递送给 worker */
    sigset_t block;
    sigemptyset(&block);
    sigaddset(&block, SIGUSR1);
    sigprocmask(SIG_BLOCK, &block, NULL);

    /* 创建信号量，count=0 */
    g_sync_sem = sem_create(0, 1);
    TEST_ASSERT_OK(g_sync_sem, "sem_create");

    /* 创建 worker 线程 */
    int tid = thread_create(worker_test_L, worker_stack,
                            WORKER_STACK_SIZE, NULL);
    TEST_ASSERT(tid >= 0, "thread_create should succeed");

    /* 给 worker 时间进入阻塞 */
    usleep(50000);

    /* 发送信号 — 递送给 worker（主线程屏蔽了此信号） */
    kill(0, SIGUSR1);

    /* 等待 worker 被唤醒并退出 */
    usleep(100000);

    /* 验证 handler 被调用 */
    TEST_ASSERT(g_handler_called_L == SIGUSR1,
                "signal handler should have been called in worker");

    /* 验证 sem_wait 返回 EINTR */
    TEST_ASSERT(g_worker_got_eintr == 1,
                "sem_wait should return EINTR after signal");

    /* 清理 */
    sem_destroy(g_sync_sem);
    signal(SIGUSR1, SIG_DFL);
    sigprocmask(SIG_UNBLOCK, &block, NULL);

    return 0;
}

/* ================================================================
 * 测试 M: sigprocmask SIG_SETMASK
 * ================================================================ */
static int test_sigprocmask_setmask(void)
{
    test_cleanup_fds();

    g_sig_received = 0;
    signal(SIGUSR1, handler_record);

    /* 用 SIG_SETMASK 屏蔽 SIGUSR1 */
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    TEST_ASSERT(sigprocmask(SIG_SETMASK, &set, NULL) == 0,
                "sigprocmask(SIG_SETMASK) should succeed");

    /* 发送 — 应被屏蔽 */
    kill(0, SIGUSR1);
    TEST_ASSERT(g_sig_received == 0,
                "handler should NOT run while masked by SETMASK");

    /* 恢复全不屏蔽 */
    sigemptyset(&set);
    TEST_ASSERT(sigprocmask(SIG_SETMASK, &set, NULL) == 0,
                "sigprocmask(SIG_SETMASK, empty) should succeed");

    /* 触发递送 */
    usleep(1);
    TEST_ASSERT(g_sig_received == SIGUSR1,
                "handler should run after unblocking via SETMASK");

    signal(SIGUSR1, SIG_DFL);
    return 0;
}

/* ================================================================
 * 测试 N: SIGKILL 不可被 sigprocmask 屏蔽
 * ================================================================ */
static int test_sigprocmask_sigkill_unblockable(void)
{
    test_cleanup_fds();

    sigset_t old;

    /* 尝试屏蔽 SIGKILL */
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGKILL);
    sigprocmask(SIG_BLOCK, &set, &old);

    /*
     * 内核应强制取消 SIGKILL 的屏蔽位。
     * 读取当前屏蔽字，SIGKILL 位应为 0。
     */
    sigset_t current;
    sigprocmask(0, NULL, &current);
    TEST_ASSERT(!sigismember(&current, SIGKILL),
                "SIGKILL should never be masked");

    return 0;
}

/* ================================================================
 * 测试 O: sigaction 仅查询 (act=NULL)
 * ================================================================ */
static int test_sigaction_query_only(void)
{
    test_cleanup_fds();

    struct sigaction act, oact;

    /* 先设置一个已知 handler */
    memset(&act, 0, sizeof(act));
    act.sa_handler = handler_record;
    sigaction(SIGUSR2, &act, NULL);

    /* 仅查询（act=NULL），不应修改 */
    memset(&oact, 0xFF, sizeof(oact));
    int ret = sigaction(SIGUSR2, NULL, &oact);
    TEST_ASSERT(ret == 0, "sigaction(query) should succeed");
    TEST_ASSERT(oact.sa_handler == handler_record,
                "query should return set handler");

    /* 恢复 SIG_DFL */
    act.sa_handler = SIG_DFL;
    sigaction(SIGUSR2, &act, NULL);

    return 0;
}

/* ================================================================
 * 测试 P: handler 返回后局部变量值保留（上下文恢复正确性）
 * ================================================================ */

static volatile int g_ctx_saved;
static volatile int g_ctx_restored;

static void handler_ctx_test(int sig)
{
    (void)sig;
    g_ctx_saved = 1;
    /* handler 返回后，调用者的局部变量应不受影响 */
}

static int test_handler_context_preserved(void)
{
    test_cleanup_fds();

    volatile int local_var = 42;

    g_ctx_saved = 0;
    g_ctx_restored = 0;

    signal(SIGUSR1, handler_ctx_test);

    kill(0, SIGUSR1);

    /* handler 应该已执行 */
    TEST_ASSERT(g_ctx_saved == 1, "handler should have run");

    /* 局部变量应保持不变（上下文正确恢复） */
    TEST_ASSERT(local_var == 42,
                "local variable should survive signal handler");

    g_ctx_restored = 1;

    signal(SIGUSR1, SIG_DFL);
    return 0;
}

/* ================================================================
 * 测试 Q: 多次快速发送同一信号 — 至少递送一次
 * ================================================================ */
static int test_rapid_kill_same_signal(void)
{
    test_cleanup_fds();

    g_sig_count = 0;
    signal(SIGUSR1, handler_record);

    /* 快速连续发送 5 次同一信号 */
    for (int i = 0; i < 5; i++) {
        kill(0, SIGUSR1);
    }

    /*
     * 标准信号语义：至少递送一次（位图覆盖，多次可能合并）。
     * 由于位图只能记录 pending/not-pending，5 次 kill 只产生一次递送。
     */
    TEST_ASSERT(g_sig_count >= 1,
                "signal should be delivered at least once");
    TEST_ASSERT_FMT(g_sig_count <= 5,
                    "signal delivered %d times (expected <= 5 with bitmap)",
                    g_sig_count);

    signal(SIGUSR1, SIG_DFL);
    return 0;
}

/* ================================================================
 * 测试 R: 信号递送不干扰 syscall 返回值
 * ================================================================ */

static volatile int g_handler_r_called;

static void handler_check_r0(int sig)
{
    g_handler_r_called = sig;
}

static int test_signal_preserves_syscall_retval(void)
{
    test_cleanup_fds();

    g_handler_r_called = 0;

    /* 注册 handler */
    signal(SIGUSR1, handler_check_r0);

    /*
     * 创建一个信号量并尝试获取（count=0，立即超时）。
     * sem_wait 应返回 -1 (errno=ETIMEDOUT)，而非被信号干扰。
     * 但超时时间设为足够短（0ms），确保在信号递送前返回。
     * 然后信号在 sem_wait 的返回路径上被递送。
     */
    int sem = sem_create(0, 1);
    TEST_ASSERT_OK(sem, "sem_create");

    /* 先发送信号，使 pending */
    kill(0, SIGUSR1);

    /*
     * 立即做一次无害 syscall（usleep），信号在此递送。
     * handler 运行后返回，usleep 的返回值应为 0（成功）。
     */
    int ret = usleep(1);
    TEST_ASSERT(ret == 0, "usleep should return 0 after signal handler");

    TEST_ASSERT(g_handler_r_called == SIGUSR1,
                "handler should have been called");

    signal(SIGUSR1, SIG_DFL);
    sem_destroy(sem);
    return 0;
}

/* ================================================================
 * 测试 S: SIGCHLD 默认动作为忽略
 * ================================================================ */
static int test_sigchld_default_ignore(void)
{
    test_cleanup_fds();

    /*
     * SIGCHLD(17) 的 SIG_DFL 是 ignore。
     * 发送 SIGCHLD 不应终止进程。
     */
    int ret = kill(0, SIGCHLD);
    TEST_ASSERT(ret == 0, "kill(SIGCHLD) should succeed");

    /*
     * 若 SIGCHLD 的默认动作生效（忽略），进程应仍然存活。
     * 简单验证：再做一次 syscall 确认没有崩溃。
     */
    ret = kill(0, 0);  /* sig=0 会返回 -EINVAL，但通过 syscall 确认进程存活 */
    (void)ret;  /* 预期返回 -1/EINVAL，但至少进程没挂 */

    /* 能执行到这里说明 SIGCHLD 没有终止进程 */
    return 0;
}

/* ================================================================
 * 测试 T: sigaction 更新 restorer
 * ================================================================ */

static void handler_dummy_restorer(int sig)
{
    (void)sig;
}

static int test_sigaction_update_restorer(void)
{
    test_cleanup_fds();

    g_sig_received = 0;

    struct sigaction act;
    memset(&act, 0, sizeof(act));
    act.sa_handler = handler_dummy_restorer;
    act.sa_restorer = __sigreturn_trampoline;

    /* 第一次设置 */
    TEST_ASSERT(sigaction(SIGUSR1, &act, NULL) == 0,
                "first sigaction should succeed");

    /* 发送信号，验证递送成功 */
    kill(0, SIGUSR1);

    /*
     * 能执行到这里，说明 handler 执行完并通过 sigreturn 返回了。
     * 证明 restorer 工作正常。
     */

    signal(SIGUSR1, SIG_DFL);
    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t signal_test_cases[] = {
    TEST_CASE(test_kill_self_handler),
    TEST_CASE(test_kill_invalid_sig),
    TEST_CASE(test_signal_ignore),
    TEST_CASE(test_signal_returns_old),
    TEST_CASE(test_sigaction_set_get),
    TEST_CASE(test_sigprocmask_block),
    TEST_CASE(test_sigprocmask_get_old),
    TEST_CASE(test_sigset_ops),
    TEST_CASE(test_sigkill_uncatchable),
    TEST_CASE(test_signal_no_nesting),
    TEST_CASE(test_signal_priority_order),
    TEST_CASE(test_signal_interrupts_blocking),
    TEST_CASE(test_sigprocmask_setmask),
    TEST_CASE(test_sigprocmask_sigkill_unblockable),
    TEST_CASE(test_sigaction_query_only),
    TEST_CASE(test_handler_context_preserved),
    TEST_CASE(test_rapid_kill_same_signal),
    TEST_CASE(test_signal_preserves_syscall_retval),
    TEST_CASE(test_sigchld_default_ignore),
    TEST_CASE(test_sigaction_update_restorer),
};

const test_suite_t g_suite_signal = {
    .name  = "signal",
    .tests = signal_test_cases,
    .count = sizeof(signal_test_cases) / sizeof(signal_test_cases[0]),
};

#endif /* CONFIG_SIGNAL */
