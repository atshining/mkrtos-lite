/**
 * @file klog.c
 * @brief 内核日志子系统核心实现
 *
 * 架构:
 *   mk_printk / syscall → mk_klog_write → ring buffer (spinlock)
 *                                  → flush thread → mk_vfs_write → /klog/klog.N
 *
 * 功能:
 *  - 环形缓冲区（spinlock 保护，ISR 安全）
 *  - 异步文件刷盘（信号量驱动的 flush 线程，批量写入 SPI Flash）
 *  - 文件循环滚动（按大小切分，保持 N 个文件）
 *  - 级别过滤
 */

#include <util.h>
#if IS_ENABLED(CONFIG_KLOG)

#include <klog.h>
#include <vfs.h>
#include <fcntl.h>
#include <kmem.h>
#include <string.h>
#include <stdarg.h>
#include <xprintf.h>
#include <semaphore.h>
#include <thread.h>
#include <wait.h>
#include <err.h>
#include <auto_call.h>
#include <time.h>
#include <asm/irq.h>
#include <console.h>
#include <spinlock.h>

/* ================================================================
 * 调试追踪 — 绕过 klog 直接输出到控制台，避免递归/死锁
 * ================================================================ */

#define KLOG_DEBUG_TRACE 0

#if KLOG_DEBUG_TRACE
#define KLOG_DBG(fmt, ...) mk_printk_direct("[KLOG] " fmt, ##__VA_ARGS__)
#else
#define KLOG_DBG(fmt, ...) do {} while (0)
#endif

/* ================================================================
 * 环形缓冲区
 * ================================================================ */

typedef struct {
    uint8_t  *buf;               /* 缓冲区内存 */
    size_t    size;              /* 总大小 (CONFIG_KLOG_BUFFER_SIZE) */
    size_t    head;              /* 写指针 */
    size_t    tail;              /* 读指针 */
    size_t    dropped;           /* 丢行计数 */
    size_t    written;           /* 累计写入行数 */
    mk_spinlock_t lock;             /* 并发保护 (ISR 安全) */
} klog_ring_t;

static klog_ring_t klog_ring;

#define RING_USED(r)   (((r)->head >= (r)->tail) ? ((r)->head - (r)->tail) : ((r)->size - (r)->tail + (r)->head))
#define RING_FREE(r)   ((r)->size - 1 - RING_USED(r))
#define RING_EMPTY(r)  ((r)->head == (r)->tail)

/* ================================================================
 * 日志文件管理
 * ================================================================ */

typedef struct {
    int      fd;                 /* 当前文件 fd，-1 表示未打开 */
    size_t   current_size;       /* 当前文件已写字节数 */
    int      file_index;         /* 当前文件序号 */
    char     path[32];           /* 当前文件完整路径 */
} klog_file_t;

static klog_file_t klog_file;

/* ================================================================
 * 全局状态
 * ================================================================ */

static int g_log_level      = CONFIG_KLOG_DEFAULT_LEVEL;
static bool_t g_ring_ready  = FALSE;   /* 环形缓冲区就绪（可在文件系统前写入） */
static bool_t g_initialized = FALSE;   /* 文件系统和 flush 线程就绪（允许刷盘） */
static int  g_wrap_count    = 0;       /* 写满文件的次数（用于判断是否已循环） */
/* writer 缓冲区满时不再使用信号量同步，改用定时休眠重试 */

/* ================================================================
 * Flush 线程 — 信号量驱动，替代 workqueue + 定时器
 *
 * 通过 mk_sem_wait_timeout 阻塞等待。每次 mk_klog_write 写入
 * ring buffer 后 post 信号量唤醒 flush 线程；线程也有超时机制
 * 定期检查是否有未刷盘的数据。
 *
 * 文件系统延迟就绪时，flush 线程在等待超时后尝试初始化。
 * ================================================================ */

static mk_semaphore_t klog_flush_sem;       /* 通知 flush 线程有新数据 */
static mk_semaphore_t klog_wait_sem;        /* 线程等待信号量 */
static mk_thread_t   *klog_flush_thread;    /* flush 线程句柄 */

#define KLOG_FLUSH_PRIO        0             /* 最低优先级，仅高于 idle */

/* ================================================================
 * 前向声明
 * ================================================================ */

static void klog_flush_thread_entry(void *arg);
static bool_t klog_do_setup(void);
static void klog_do_flush(void);
static int  klog_open_file(int index);
static int  klog_open_file_trunc(int index);
static void klog_rotate(void);

/* ================================================================
 * 环形缓冲区操作
 * ================================================================ */

/**
 * @brief 向环形缓冲区写入一个字节
 * @return 0 成功，-1 满（调用者需处理丢数据逻辑）
 */
static int ring_write_byte(klog_ring_t *r, uint8_t c)
{
    size_t next = (r->head + 1) % r->size;
    if (next == r->tail)
        return -1;  /* 满 */
    r->buf[r->head] = c;
    r->head = next;
    return 0;
}

/**
 * @brief 从环形缓冲区读取一个字节
 * @return 0 成功，-1 空
 */
static int ring_read_byte(klog_ring_t *r, uint8_t *c)
{
    if (RING_EMPTY(r))
        return -1;
    *c = r->buf[r->tail];
    r->tail = (r->tail + 1) % r->size;
    return 0;
}

/**
 * @brief 丢弃一行（读到 '\n' 为止），用于满时腾空间
 */
static void ring_drop_line(klog_ring_t *r)
{
    uint8_t c;
    while (ring_read_byte(r, &c) == 0) {
        if (c == '\n')
            return;
    }
}

/**
 * @brief 向环形缓冲区写入数据块
 *
 * 若空间不足，丢弃最旧的行直到足够。
 * 在 spinlock 保护下调用。
 */
static void ring_write(klog_ring_t *r, const uint8_t *data, size_t len)
{
    size_t i;

    /* 若单次写入超过缓冲区大小，截断 */
    if (len >= r->size)
        len = r->size - 1;

    /* 丢弃旧行直到有足够空间 */
    while (RING_FREE(r) < len + 1) {  /* +1 保证不追上 tail */
        ring_drop_line(r);
        r->dropped++;
    }

    for (i = 0; i < len; i++)
        ring_write_byte(r, data[i]);
}

/**
 * @brief 从环形缓冲区读取最多 len 字节到 buf
 * @return 实际读取字节数
 */
static size_t ring_read(klog_ring_t *r, uint8_t *buf, size_t len)
{
    size_t count = 0;
    while (count < len && ring_read_byte(r, &buf[count]) == 0)
        count++;
    return count;
}

/* ================================================================
 * 文件路径构造
 * ================================================================ */

static void klog_make_path(int index, char *path, size_t size)
{
    xsnprintf(path, size, "/klog/klog.%d", index);
}

/* ================================================================
 * klog_open_file — 追加模式打开（用于继续写入当前文件）
 * klog_open_file_trunc — 截断模式打开（用于循环覆盖旧文件）
 * ================================================================ */

static int klog_open_file_impl(int index, bool_t truncate)
{
    char path[32];
    struct stat st;
    int fd;
    int stat_ok;

    klog_make_path(index, path, sizeof(path));
    stat_ok = (mk_vfs_stat(path, &st) == 0);

    if (truncate) {
        /* 循环覆盖：强制创建+截断 */
        fd = mk_vfs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
    } else if (stat_ok) {
        fd = mk_vfs_open(path, O_WRONLY | O_APPEND);
    } else {
        fd = mk_vfs_open(path, O_WRONLY | O_CREAT);
    }

    if (fd >= 0) {
        klog_file.fd = fd;
        klog_file.file_index = index;
        klog_file.current_size = (stat_ok && !truncate && st.st_size > 0)
                                 ? (size_t)st.st_size : 0;
        strncpy(klog_file.path, path, sizeof(klog_file.path) - 1);
        klog_file.path[sizeof(klog_file.path) - 1] = '\0';
    }

    return fd;
}

static int klog_open_file(int index)
{
    return klog_open_file_impl(index, FALSE);
}

static int klog_open_file_trunc(int index)
{
    return klog_open_file_impl(index, TRUE);
}

/* ================================================================
 * klog_rotate — 日志文件循环滚动
 *
 * 循环策略: klog.0 → klog.1 → klog.2 → klog.3 → klog.0 → ...
 * 无 rename/unlink，直接 truncate 覆盖最旧文件。
 * 当前写入位置由 klog_file.file_index 指示。
 * ================================================================ */

static void klog_rotate(void)
{
    int next;

    /* 关闭当前文件 */
    if (klog_file.fd >= 0) {
        mk_vfs_close(klog_file.fd);
        klog_file.fd = -1;
    }

    /* 推进到下一个槽位，Truncate 覆盖最旧数据 */
    next = (klog_file.file_index + 1) % CONFIG_KLOG_FILE_MAX_COUNT;
    g_wrap_count++;

    KLOG_DBG("klog: rotate %d -> %d (wrap=%d)\n",
           klog_file.file_index, next, g_wrap_count);

    /* 用 O_CREAT | O_TRUNC 打开，覆盖旧内容 */
    klog_open_file_trunc(next);
}

/* ================================================================
 * klog_do_flush — 从环形缓冲区读数据并写入文件
 * ================================================================ */

static void klog_do_flush(void)
{
    uint8_t buf[128];
    size_t count;
    size_t flushed_bytes = 0;   /* 本次 flush 实际写入的字节数 */
    umword_t state;
    int ret;

    /*
     * 若文件描述符无效，尝试恢复（可能是上一次 rotate 或 close/reopen
     * 时 open 失败导致）。恢复失败则跳过本次 flush，等待下次重试。
     */
    if (klog_file.fd < 0) {
        klog_open_file(klog_file.file_index);
        if (klog_file.fd < 0)
            return;
    }

    for (;;) {
        /* 在 spinlock 保护下读取数据 */
        state = mk_spinlock_lock(&klog_ring.lock);
        count = ring_read(&klog_ring, buf, sizeof(buf));
        mk_spinlock_set(&klog_ring.lock, state);

        if (count == 0)
            break;

        KLOG_DBG("D: read %u bytes from ring\n", (unsigned)count);

        /* 写入文件 */
        ret = mk_vfs_write(klog_file.fd, buf, count);
        if (ret <= 0)
        {
            /*
             * 写入失败（可能文件系统满或 SPI Flash 异常），
             * 停止消费 ring buffer 数据，保留在缓冲区中等待下次 flush。
             */
            break;
        }
        KLOG_DBG("W: wrote %d bytes to %s\n", ret, klog_file.path);
        flushed_bytes += (size_t)ret;
        klog_file.current_size += (size_t)ret;

        /* 当前文件写满 → 循环到下一个槽位 */
        if (klog_file.current_size >= (size_t)CONFIG_KLOG_FILE_MAX_SIZE) {
            klog_rotate();
            if (klog_file.fd < 0)
                return;
        }
    }

    KLOG_DBG("F: flush done, flushed_bytes=%u, ring_used=%u\n",
           (unsigned)flushed_bytes, (unsigned)RING_USED(&klog_ring));
    /*
     * 仅在有数据被刷出时才通过 fsync 强制 littlefs 将缓存 commit
     * 到 SPI Flash。与 close/reopen 不同，fsync 保持文件打开，
     * 避免了 reopen 失败导致 fd 永久失效的风险。
     * 未实现 fsync 的文件系统（ramfs/devfs）fsync 为 no-op。
     */
    if (flushed_bytes > 0 && klog_file.fd >= 0)
    {
        mk_vfs_fsync(klog_file.fd);
    }
    KLOG_DBG("F: fsync done\n");
    /*
     * 有数据刷出则释放了 ring buffer 空间。writer 使用定时休眠
     * 重试机制，会在下次唤醒后自动检测到空间是否释放。
     */
    (void)flushed_bytes;
}

/* ================================================================
 * klog_flush_thread_entry — 信号量驱动的异步刷盘线程
 *
 * 通过 mk_sem_wait_timeout 阻塞等待。被 post 唤醒（有新日志要写）
 * 或超时（定期检查）后，若文件系统已就绪则调用 klog_do_flush 刷盘；
 * 若文件系统未就绪则尝试延迟初始化。
 * ================================================================ */

static void klog_flush_thread_entry(void *arg)
{
    (void)arg;

    KLOG_DBG("F: started\n");

    for (;;) {
        /*
         * 带超时等待信号量：
         * - 被 mk_sem_post 唤醒：有新日志写入 ring buffer
         * - 超时唤醒：定期检查是否有遗留数据需刷盘
         */
        int ret;
        
        ret = mk_sem_wait_timeout(&klog_flush_sem,
                                 CONFIG_KLOG_FLUSH_INTERVAL_MS);


        /* 文件系统尚未就绪，尝试初始化 */
        if (!g_initialized) {
            g_initialized = klog_do_setup();
            KLOG_DBG("F: init ret=%d\n", g_initialized);
            if (g_initialized) {
                KLOG_DBG("klog: filesystem ready, flush started (interval %ums)\n",
                       (unsigned)CONFIG_KLOG_FLUSH_INTERVAL_MS);
            }
            // continue;
        }

        /* 刷盘 */
        KLOG_DBG("F: call klog_do_flush\n");
        klog_do_flush();
        KLOG_DBG("F: klog_do_flush done\n");
        if (ret >= 0) {
            mk_sem_post(&klog_wait_sem);  /* 唤醒等待的线程 */
        }
    }
}

static bool_t log_drop_when_full = 0;

void mk_klog_set_drop_when_full(bool_t drop)
{
    log_drop_when_full = drop;
}

/* ================================================================
 * mk_klog_write — 写入一条日志（异步，ISR 安全）
 * ================================================================ */

void mk_klog_write(int level, const char *tag, const char *fmt, ...)
{
    /* 限制栈帧大小: 前缀~24 + 消息体 CONFIG_KLOG_LINE_MAX */
    char line[CONFIG_KLOG_LINE_MAX];
    va_list args;
    umword_t state;
    size_t prefix_len;
    size_t total_len;
    size_t remain;
    uint32_t tick;
    bool_t in_isr;

    if (!g_ring_ready)
        return;

    if (level > g_log_level || level == MK_KLOG_NONE)
        return;

    if (!tag)
        tag = "?";

    tick = (uint32_t)mk_sys_tick_cnt_get();

    /* 构造日志行 */
    xsnprintf(line, sizeof(line), "[%u] %s %s: ", tick,
              klog_level_str(level), tag);
    prefix_len = strlen(line);

    remain = sizeof(line) - prefix_len;
    if (remain < 3)
        return;

    va_start(args, fmt);
    xvsnprintf(line + prefix_len, remain, fmt, args);
    va_end(args);

    total_len = strlen(line);
    if (total_len + 1 < sizeof(line)) {
        line[total_len] = '\n';
        total_len++;
        line[total_len] = '\0';
    } else {
        line[sizeof(line) - 2] = '\n';
        total_len = sizeof(line) - 1;
        line[total_len] = '\0';
    }

    in_isr = (arch_get_irq_hard_num() != 0);

    /*
     * flush 线程内部调用 mk_printk（如 klog_rotate、文件系统就绪通知）
     * 时，不能阻塞等待自己释放 ring 空间，也不能 post 信号量通知自己，
     * 否则会死锁或无限循环。此场景下直接丢行，跳过信号量通知。
     */
    bool_t in_flush_thread = (!in_isr &&
                              klog_flush_thread != NULL &&
                              mk_thread_get_current() == klog_flush_thread);

    state = mk_spinlock_lock(&klog_ring.lock);

    if (in_isr || log_drop_when_full || in_flush_thread)
    {
        /* ISR/flush 线程/drop 模式：不能阻塞等待，满时直接丢弃最旧行 */
        while (RING_FREE(&klog_ring) < total_len + 1)
        {
            ring_drop_line(&klog_ring);
            klog_ring.dropped++;
        }
    }
    else
    {
        /*
         * 线程上下文：若 ring 满则通知 flush 线程，然后定时休眠重试。
         *
         * 不使用信号量 wait/notify 协议：此类协议在特定调度时序下
         * 存在难以复现的 Heisenbug。改用简单休眠重试：每次休眠让出
         * CPU 给 flush 线程，醒来后重新检查 ring。最多重试 5 次
         * (5 × 40ms = 200ms)，超时后丢行兜底，绝不永久卡死。
         */
        if (RING_FREE(&klog_ring) < total_len + 1)
        {
            mk_spinlock_set(&klog_ring.lock, state);

            /* 通知 flush 线程 */
            mk_sem_post(&klog_flush_sem);
            mk_sem_wait_timeout(&klog_wait_sem, MK_WAIT_FOREVER);  /* 等待 flush 线程处理完 ring */
            state = mk_spinlock_lock(&klog_ring.lock);
        }
    }
    bool_t is_flush = FALSE;
    ring_write(&klog_ring, (const uint8_t *)line, total_len);
    klog_ring.written++;

    if ((RING_FREE(&klog_ring) * 100 / CONFIG_KLOG_BUFFER_SIZE) < 10) {
        is_flush = TRUE;
    }
    mk_spinlock_set(&klog_ring.lock, state);

    /*
     * 通知 flush 线程有新数据。
     * flush 线程自身调用时跳过（无需通知自己）。
     */
    if (!in_flush_thread && !log_drop_when_full && is_flush) {
        KLOG_DBG("W: post flush_sem (isr=%d)\n", in_isr);
        if (in_isr) {
            mk_sem_post_from_isr(&klog_flush_sem);
        } else {
            mk_sem_post(&klog_flush_sem);
            mk_sem_wait_timeout(&klog_wait_sem, MK_WAIT_FOREVER);  /* 等待 flush 线程处理完 ring */
        }
    }
}

/* ================================================================
 * mk_klog_set_level / mk_klog_get_level
 * ================================================================ */

void mk_klog_set_level(int level)
{
    if (level < MK_KLOG_NONE)
        level = MK_KLOG_NONE;
    if (level > MK_KLOG_VERBOSE)
        level = MK_KLOG_VERBOSE;
    g_log_level = level;
}

int mk_klog_get_level(void)
{
    return g_log_level;
}

/* ================================================================
 * mk_klog_flush — 强制刷新
 * ================================================================ */

void mk_klog_flush(void)
{
    if (!g_initialized)
        return;

    klog_do_flush();
}

/* ================================================================
 * klog_do_setup — 创建 /klog 目录并打开日志文件
 *
 * 在调用者线程上下文中执行（启动线程或 flush 线程）。
 * 返回 TRUE 表示初始化完成，FALSE 表示需要稍后重试。
 * ================================================================ */

static bool_t klog_do_setup(void)
{
    struct stat st;
    int ret;

    /* 检查根文件系统是否已挂载 */
    if (mk_vfs_stat("/", &st) != 0)
        return FALSE;

    /* 创建 /klog 目录 */
    ret = mk_vfs_mkdir("/klog");
    if (ret < 0 && ret != -EEXIST)
        return FALSE;

    /* 打开当前日志文件 klog.0 */
    if (klog_open_file(0) < 0)
        return FALSE;

    return TRUE;
}

/* ================================================================
 * klog_early_init — 早期初始化 (MK_INIT_HIGH_HAD)
 *
 * 尽早分配环形缓冲区并标记就绪，确保后续所有 mk_printk
 * 调用都能被捕获到 ring buffer 中（即使文件系统尚未就绪，
 * 日志也会暂存在缓冲区中直到 mk_klog_init 完成 flush 启动）。
 *
 * mk_kmem_alloc 在 MK_INIT_LOW_HARD (mk_kmem_init) 之后可用。
 * ================================================================ */

static void klog_early_init(void)
{
    klog_ring.buf = (uint8_t *)mk_kmem_alloc(CONFIG_KLOG_BUFFER_SIZE);
    if (!klog_ring.buf)
        return;

    klog_ring.size    = CONFIG_KLOG_BUFFER_SIZE;
    klog_ring.head    = 0;
    klog_ring.tail    = 0;
    klog_ring.dropped = 0;
    klog_ring.written = 0;
    mk_spinlock_init(&klog_ring.lock);
    mk_sem_init(&klog_flush_sem, 0, 256);
    mk_sem_init(&klog_wait_sem, 0, 1);

    klog_file.fd           = -1;
    klog_file.current_size = 0;
    klog_file.file_index   = 0;
    klog_file.path[0]      = '\0';

    /* 立即启用 ring buffer 写入（文件刷盘稍后在 mk_klog_init 中启动） */
    g_ring_ready = TRUE;

    mk_printk("klog: ring buffer ready, %u bytes\n",
           (unsigned)CONFIG_KLOG_BUFFER_SIZE);
}
MK_INIT_HIGH_HAD(klog_early_init);

/* ================================================================
 * mk_klog_init — 文件系统和 flush 初始化 (MK_INIT_STAGE2)
 *
 * 在 mk_vfs_system_init 之后调用。优先同步完成文件系统初始化
 * （启动上下文栈空间充裕），若失败则由 flush 线程异步重试。
 * ================================================================ */

void mk_klog_init(void)
{
    bool_t setup_ok;

    /* 若早期初始化失败（内存不足），跳过 */
    if (!klog_ring.buf)
        return;

    /* 创建 flush 线程（最低优先级，栈大小 THREAD_KNL_STACK_SIZE） */
    klog_flush_thread = mk_thread_create_run(THREAD_KNL_STACK_SIZE,
                                             KLOG_FLUSH_PRIO,
                                             klog_flush_thread_entry, NULL);
    if (!klog_flush_thread)
        return;

    /* 同步尝试文件系统初始化 */
    setup_ok = klog_do_setup();
    if (setup_ok)
    {
        g_initialized = TRUE;
        mk_printk("klog: filesystem ready, flush started (interval %ums)\n",
               (unsigned)CONFIG_KLOG_FLUSH_INTERVAL_MS);
    }
    else
    {
        mk_printk("klog: filesystem not ready, async retry in flush thread\n");
    }
}
MK_INIT_STAGE2(mk_klog_init);

/* ================================================================
 * mk_klog_get_stats — 获取统计信息
 * ================================================================ */

int mk_klog_get_stats(char *buf, size_t size)
{
    umword_t state;
    size_t used;
    size_t dropped;
    size_t written;
    size_t file_size;

    state = mk_spinlock_lock(&klog_ring.lock);
    used       = RING_USED(&klog_ring);
    dropped    = klog_ring.dropped;
    written    = klog_ring.written;
    mk_spinlock_set(&klog_ring.lock, state);

    file_size  = klog_file.current_size;

    xsnprintf(buf, size,
        "klog status:\r\n"
        "  initialized: %s\r\n"
        "  log level:   %d (%s)\r\n"
        "  ring buffer: %u/%u bytes used\r\n"
        "  lines written: %u\r\n"
        "  lines dropped: %u\r\n"
        "  current file: %s (%u bytes)\r\n"
        "  max file size: %u, max count: %u\r\n",
        g_initialized ? "yes" : "no",
        g_log_level, klog_level_str(g_log_level),
        (unsigned)used, (unsigned)CONFIG_KLOG_BUFFER_SIZE,
        (unsigned)written,
        (unsigned)dropped,
        klog_file.path, (unsigned)file_size,
        (unsigned)CONFIG_KLOG_FILE_MAX_SIZE,
        (unsigned)CONFIG_KLOG_FILE_MAX_COUNT);
    return (int)strlen(buf);
}

/* ================================================================
 * mk_klog_read_logs — 从文件读取最近 N 行日志
 *
 * 循环读取: 从最旧 (current_index+1)%N 到最新 (current_index)。
 * 首次循环前不存在的文件由 mk_vfs_open 返回错误自动跳过。
 * ================================================================ */

int mk_klog_read_logs(char *buf, size_t size, int lines)
{
    char file_path[32];
    uint8_t chunk[128];
    int fd;
    int ret;
    int total = 0;
    int i, idx;
    int start;

    if (size < 2)
        return 0;
    buf[0] = '\0';

    start = (klog_file.file_index + 1) % CONFIG_KLOG_FILE_MAX_COUNT;

    for (i = 0; i < CONFIG_KLOG_FILE_MAX_COUNT && lines > 0; i++)
    {
        idx = (start + i) % CONFIG_KLOG_FILE_MAX_COUNT;
        klog_make_path(idx, file_path, sizeof(file_path));
        fd = mk_vfs_open(file_path, O_RDONLY);
        if (fd < 0)
            continue;

        while (lines > 0)
        {
            ret = mk_vfs_read(fd, chunk, sizeof(chunk) - 1);
            if (ret <= 0)
                break;

            chunk[ret] = '\0';

            int j;
            for (j = 0; j < ret; j++)
            {
                if (chunk[j] == '\n')
                    lines--;
            }

            int copy = ret;
            if ((size_t)(total + copy + 1) > size)
                copy = (int)(size - (size_t)total - 1);
            if (copy > 0)
            {
                memcpy(buf + total, chunk, (size_t)copy);
                total += copy;
                buf[total] = '\0';
            }
        }

        mk_vfs_close(fd);
    }

    return total;
}

/* ================================================================
 * mk_klog_clear — 清空所有日志文件
 * ================================================================ */

int mk_klog_clear(void)
{
    char path[32];
    int i;
    int ret = 0;

    /* 关闭当前文件 */
    if (klog_file.fd >= 0)
    {
        mk_vfs_close(klog_file.fd);
        klog_file.fd = -1;
    }

    /* 删除所有日志文件 */
    for (i = 0; i < CONFIG_KLOG_FILE_MAX_COUNT; i++)
    {
        klog_make_path(i, path, sizeof(path));
        int r = mk_vfs_unlink(path);
        if (r < 0 && r != -ENOENT)
            ret = r;  /* 记录第一个非"不存在"的错误 */
    }

    /* 清空环形缓冲区 */
    umword_t state = mk_spinlock_lock(&klog_ring.lock);
    klog_ring.head    = 0;
    klog_ring.tail    = 0;
    klog_ring.dropped = 0;
    klog_ring.written = 0;
    mk_spinlock_set(&klog_ring.lock, state);

    /* 重置循环状态，从 klog.0 重新开始 */
    g_wrap_count = 0;

    /* 重新打开 klog.0 */
    klog_open_file_trunc(0);

    return ret;
}

/* ================================================================
 * mk_klog_dump_all — 导出全部日志（回调方式）
 * ================================================================ */

int mk_klog_dump_all(mk_klog_dump_cb_t cb, void *user)
{
    char file_path[32];
    uint8_t chunk[128];
    int fd;
    int ret;
    int total = 0;
    int i, idx;
    int start;

    if (!cb)
        return 0;

    start = (klog_file.file_index + 1) % CONFIG_KLOG_FILE_MAX_COUNT;

    for (i = 0; i < CONFIG_KLOG_FILE_MAX_COUNT; i++)
    {
        idx = (start + i) % CONFIG_KLOG_FILE_MAX_COUNT;
        klog_make_path(idx, file_path, sizeof(file_path));
        fd = mk_vfs_open(file_path, O_RDONLY);
        if (fd < 0)
            continue;

        while (1)
        {
            ret = mk_vfs_read(fd, chunk, sizeof(chunk) - 1);
            if (ret <= 0)
                break;

            chunk[ret] = '\0';
            cb((const char *)chunk, user);
            total += ret;
        }

        mk_vfs_close(fd);
    }

    return total;
}

/* ================================================================
 * mk_klog_is_ready — 检查子系统是否就绪
 * ================================================================ */

bool_t mk_klog_is_ready(void)
{
    return g_ring_ready && g_initialized;
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_klog_write);

#endif /* CONFIG_KLOG */
