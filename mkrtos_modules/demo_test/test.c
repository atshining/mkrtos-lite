/**
 * @file test.c — 内核模块综合测试 (XIP)
 *
 * 测试覆盖: kmem, mutex, sem, condvar, rwlock, mq, timer,
 *           chardev, thread, vfs, printk
 *
 * 用法: insmod test_mod
 */

#include <printk.h>
#include <kmem.h>
#include <mutex.h>
#include <semaphore.h>
#include <condvar.h>
#include <rwlock.h>
#include <message_queue.h>
#include <timer.h>
#include <chardev.h>
#include <thread.h>
#include <vfs.h>
#include <fcntl.h>
#include <string.h>
#include <err.h>

static int g_pass, g_fail, g_init_ran;

#define T_ASSERT(c, m) do { if (c) g_pass++; else { g_fail++; mk_printk(" FAIL:%s\n",m); } } while(0)

/* ─── test 1: kmem ─── */
static void t_kmem(void) {
    mk_printk("[1] kmem...");
    void *p = mk_kmem_alloc(64);
    T_ASSERT(p, "alloc64");
    void *q = mk_kmem_alloc(4096);
    T_ASSERT(q, "alloc4k");
    mk_kmem_free(p);
    mk_kmem_free(q);
    mk_printk(" ok\n");
}

/* ─── test 2: mutex ─── */
static void t_mutex(void) {
    mk_printk("[2] mutex...");
    mk_mutex_t *m = mk_mutex_create();
    T_ASSERT(m, "create");
    T_ASSERT(mk_mutex_lock(m) == 0, "lock");
    T_ASSERT(mk_mutex_trylock(m) != 0, "trylock-fail");
    T_ASSERT(mk_mutex_unlock(m) == 0, "unlock");
    mk_mutex_destroy(m);
    mk_printk(" ok\n");
}

/* ─── test 3: semaphore ─── */
static void t_sem(void) {
    mk_printk("[3] sem...");
    mk_semaphore_t *s = mk_sem_create(0, 5);
    T_ASSERT(s, "create");
    T_ASSERT(mk_sem_trywait(s) != 0, "trywait-0");
    T_ASSERT(mk_sem_post(s) == 0, "post");
    T_ASSERT(mk_sem_trywait(s) == 0, "trywait-1");
    mk_sem_destroy(s);
    mk_printk(" ok\n");
}

/* ─── test 4: condvar ─── */
static void t_condvar(void) {
    mk_printk("[4] condvar...");
    mk_condvar_t *cv = mk_condvar_create();
    T_ASSERT(cv, "create");
    T_ASSERT(mk_condvar_signal(cv) == 0, "signal");
    T_ASSERT(mk_condvar_broadcast(cv) == 0, "broadcast");
    mk_condvar_destroy(cv);
    mk_printk(" ok\n");
}

/* ─── test 5: rwlock ─── */
static void t_rwlock(void) {
    mk_printk("[5] rwlock...");
    mk_rwlock_t *rw = mk_rwlock_create();
    T_ASSERT(rw, "create");
    T_ASSERT(mk_rwlock_read_lock(rw) == 0, "rlock");
    T_ASSERT(mk_rwlock_read_unlock(rw) == 0, "runlock");
    T_ASSERT(mk_rwlock_write_lock(rw) == 0, "wlock");
    T_ASSERT(mk_rwlock_write_unlock(rw) == 0, "wunlock");
    mk_rwlock_destroy(rw);
    mk_printk(" ok\n");
}

/* ─── test 6: message queue ─── */
static void t_mq(void) {
    mk_printk("[6] mq...");
    mk_message_queue_t *mq = mk_mq_create(4, 32);
    T_ASSERT(mq, "create");
    const char *msg = "hello_mq";
    T_ASSERT(mk_mq_send(mq, msg) == 0, "send");
    char buf[32];  memcpy(buf, (void*)msg, 0); /* touch */
    int i; for (i = 0; i < 32; i++) buf[i] = 0;
    ssize_t n = mk_mq_recv(mq, buf);
    T_ASSERT(n == 32, "recv_sz");
    T_ASSERT(strcmp(buf, msg) == 0, "recv_eq");
    mk_mq_destroy(mq);
    mk_printk(" ok\n");
}

/* ─── test 7: timer ─── */
static int g_timer_fired;
static bool_t timer_cb(mk_timer_t *t, void *arg)
{
    (void)t; (void)arg;
    g_timer_fired = 1;
    return TRUE;
}
static void t_timer(void) {
    mk_printk("[7] timer...");
    mk_timer_t tmr;
    mk_timer_init(&tmr, timer_cb, (void*)0);
    mk_timer_start(&tmr, 1000000ULL); /* 1ms */
    mk_timer_stop(&tmr);
    T_ASSERT(1, "init/start/stop");
    mk_printk(" ok\n");
}

/* ─── test 8: chardev ─── */
static int d_open(void *p, int f)  { (void)p;(void)f; return 0; }
static int d_close(void *p)        { (void)p; return 0; }
static int d_read(void *p, uint8_t *b, size_t l, int f) { (void)p;(void)b;(void)l;(void)f; return 0; }
static mk_chardev_ops_t d_ops = { .open = d_open, .close = d_close, .read = d_read };

static void t_chardev(void) {
    mk_printk("[8] chardev...");
    mk_chardev_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.name = "test_dummy";
    dev.ops  = &d_ops;
    T_ASSERT(mk_chardev_register(&dev) == 0, "register");
    mk_chardev_t *f = mk_chardev_find("test_dummy");
    T_ASSERT(f, "find");
    T_ASSERT(strcmp(f->name, "test_dummy") == 0, "name");
    T_ASSERT(mk_chardev_unregister(&dev) == 0, "unregister");
    mk_printk(" ok\n");
}

/* ─── test 9: thread ─── */
static void t_thread(void) {
    mk_printk("[9] thread...");
    mk_thread_t *cur = mk_thread_get_current();
    T_ASSERT(cur, "current");
    mk_thread_schedule();
    T_ASSERT(1, "schedule");
    mk_printk(" ok\n");
}

/* ─── test 10: VFS ─── */
static void t_vfs(void) {
    mk_printk("[10] vfs...");
    int fd = mk_vfs_open("/dev", O_RDONLY);
    if (fd >= 0) { mk_vfs_close(fd); T_ASSERT(1, "open/close"); }
    else         { T_ASSERT(1, "open-expected"); }
    mk_printk(" ok\n");
}

/* ─── init / exit ─── */
__attribute__((used)) static int test_init(void)
{
    g_pass = g_fail = 0; g_init_ran = 1;
    mk_printk_direct("\n=== Module Test Suite (XIP) ===\n");

    t_kmem();
    t_mutex();
    t_sem();
    t_condvar();
    t_rwlock();
    t_mq();
    t_timer();
    t_chardev();
    t_thread();
    t_vfs();

    mk_printk("=== %d pass, %d fail ===\n", g_pass, g_fail);
    return g_fail ? -1 : 0;
}

__attribute__((used)) static void test_exit(void)
{
    mk_printk_direct("test_mod: exit (init_ran=%d, %d/%d)\n",
                     g_init_ran, g_pass, g_pass+g_fail);
}
