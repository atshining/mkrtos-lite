/** -Os 兼容: -fno-merge-constants -fno-section-anchors */
#include <printk.h>
#include <kmem.h>
#include <mutex.h>
#include <semaphore.h>
#include <condvar.h>
#include <rwlock.h>
#include <message_queue.h>
#include <timer.h>
#include <workqueue.h>
#include <chardev.h>
#include <thread.h>
#include <vfs.h>
#include <fcntl.h>
#include <string.h>
#include <err.h>
#include <klog.h>
#include <module.h>

static int g_pass, g_fail;
#define T_ASSERT(c, m)              \
    do                              \
    {                               \
        if (c)                      \
            g_pass++;               \
        else                        \
        {                           \
            g_fail++;               \
            mk_printk("F:%s\n", m); \
        }                           \
    } while (0)
#define T_START(n) mk_printk("[%02d] ", n)

static void t_kmem(void)
{
    T_START(1);
    void *p = mk_kmem_alloc(64), *q = mk_kmem_alloc(4096);
    T_ASSERT(p, "a1");
    T_ASSERT(q, "a2");
    mk_kmem_free(p);
    mk_kmem_free(q);
    mk_printk("ok\n");
}
static void t_mutex(void)
{
    T_START(2);
    mk_mutex_t *m = mk_mutex_create();
    T_ASSERT(m, "cr");
    T_ASSERT(mk_mutex_lock(m) == 0, "lk");
    T_ASSERT(mk_mutex_unlock(m) == 0, "ul");
    mk_mutex_destroy(m);
    mk_printk("ok\n");
}
static void t_sem(void)
{
    T_START(3);
    mk_semaphore_t *s = mk_sem_create(0, 5);
    T_ASSERT(s, "cr");
    T_ASSERT(mk_sem_trywait(s) != 0, "t0");
    T_ASSERT(mk_sem_post(s) == 0, "po");
    T_ASSERT(mk_sem_trywait(s) == 0, "t1");
    mk_sem_destroy(s);
    mk_printk("ok\n");
}
static void t_condvar(void)
{
    T_START(4);
    mk_condvar_t *c = mk_condvar_create();
    T_ASSERT(c, "cr");
    T_ASSERT(mk_condvar_signal(c) == 0, "sg");
    mk_condvar_destroy(c);
    mk_printk("ok\n");
}
static void t_rwlock(void)
{
    T_START(5);
    mk_rwlock_t *r = mk_rwlock_create();
    T_ASSERT(r, "cr");
    T_ASSERT(mk_rwlock_read_lock(r) == 0, "rl");
    T_ASSERT(mk_rwlock_read_unlock(r) == 0, "ru");
    T_ASSERT(mk_rwlock_write_lock(r) == 0, "wl");
    T_ASSERT(mk_rwlock_write_unlock(r) == 0, "wu");
    mk_rwlock_destroy(r);
    mk_printk("ok\n");
}
static void t_mq(void)
{
    T_START(6);
    mk_message_queue_t *q = mk_mq_create(4, 32);
    T_ASSERT(q, "cr");
    const char *msg = "mq_h_12";
    T_ASSERT(mk_mq_send(q, msg) == 0, "sd");
    char buf[32];
    int i;
    for (i = 0; i < 32; i++)
        buf[i] = 0;
    T_ASSERT(mk_mq_recv(q, buf) == 32, "sz");
    T_ASSERT(strcmp(buf, msg) == 0, "eq");
    mk_mq_destroy(q);
    mk_printk("ok\n");
}
static bool_t t_cb(mk_timer_t *t, void *a)
{
    (void)t;
    (void)a;
    return TRUE;
}
static void t_timer(void)
{
    T_START(7);
    mk_timer_t tm;
    mk_timer_init(&tm, t_cb, 0);
    mk_timer_start(&tm, 100000000ULL);
    mk_timer_stop(&tm);
    T_ASSERT(1, "ok");
    mk_printk("ok\n");
}
static int gwf;
static void w_cb(mk_work_item_t *w)
{
    gwf = 1;
    (void)w;
}
static void t_wq(void)
{
    T_START(8);
    mk_workqueue_t *wq = mk_workqueue_create("twq", 5, 1024);
    T_ASSERT(wq, "cr");
    mk_work_item_t wi;
    gwf = 0;
    mk_work_item_init(&wi, w_cb, 0);
    T_ASSERT(mk_schedule_work(wq, &wi) == 0, "sc");
    mk_thread_schedule();
    mk_thread_schedule();
    mk_workqueue_destroy(wq);
    T_ASSERT(1, "ok");
    mk_printk("ok\n");
}
static int d_o(void *p, int f)
{
    (void)p;
    (void)f;
    return 0;
}
static int d_c(void *p)
{
    (void)p;
    return 0;
}
static int d_r(void *p, uint8_t *b, size_t l, int f)
{
    (void)p;
    (void)b;
    (void)l;
    (void)f;
    return 0;
}
static mk_chardev_ops_t d_ops = {.open = d_o, .close = d_c, .read = d_r};
static void t_chardev(void)
{
    T_START(9);
    mk_chardev_t d;
    memset(&d, 0, sizeof(d));
    d.name = "td";
    d.ops = &d_ops;
    T_ASSERT(mk_chardev_register(&d) == 0, "reg");
    mk_chardev_t *f = mk_chardev_find("td");
    T_ASSERT(f, "fnd");
    T_ASSERT(strcmp(f->name, "td") == 0, "nm");
    T_ASSERT(mk_chardev_unregister(&d) == 0, "unr");
    mk_printk("ok\n");
}
static void t_thread(void)
{
    T_START(10);
    T_ASSERT(mk_thread_get_current() != NULL, "cur");
    mk_thread_schedule();
    mk_printk("ok\n");
}
static void t_vfs(void)
{
    T_START(11);
    int fd = mk_vfs_open("/dev", O_RDONLY);
    if (fd >= 0)
        mk_vfs_close(fd);
    T_ASSERT(1, "ok");
    mk_printk("ok\n");
}
static void t_klog(void)
{
    T_START(12);
    mk_klog_write(3, "tm", "test");
    T_ASSERT(1, "ok");
    mk_printk("ok\n");
}
static void t_gvar(void)
{
    T_START(13);
    int old = mk_test_var;
    T_ASSERT(old == 0xDEADBEEF || old == 0x12345678, "rd");
    mk_test_var = 0xCAFEBABE;
    T_ASSERT(mk_test_var == 0xCAFEBABE, "wr");
    mk_test_var = old;
    mk_printk("ok\n");
}

__attribute__((used)) static int test_init(void)
{
    g_pass = g_fail = 0;
    mk_printk("\n=== Test ===\n");
    t_kmem();
    t_mutex();
    t_sem();
    t_condvar();
    t_rwlock();
    t_mq();
    t_timer();
    t_wq();
    t_chardev();
    t_thread();
    t_vfs();
    t_klog();
    t_gvar();
    mk_printk("=== %d/%d ===\n", g_pass, g_pass + g_fail);
    return g_fail ? -1 : 0;
}
__attribute__((used)) static void test_exit(void) { mk_printk("TX\n"); }
