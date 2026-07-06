/**
 * @file socket_vfs.c
 * @brief Socket VFS 集成实现
 */

#include "socket_vfs.h"

#include <util.h>
#include <kmem.h>
#include <err.h>
#include <string.h>
#include <printk.h>
#include <chardev.h>  /* mk_poll_waiter_t */
#include <poll.h>
#include <thread.h>   /* mk_thread_signal_wakeup */
#include <cpulock.h>  /* mk_cpulock_lock/set */

#include "lwip/api.h"

/* ---- 全局 socket node (所有 socket fd 共享) ---- */
static mk_vfs_node_t g_socket_node;
static bool_t        g_socket_vfs_ready = FALSE;

/* 全局 poll_wq: 所有 socket fd 指向此处，tcpip 收包时通知 */
static mk_slist_head_t g_socket_poll_wq = SLIST_HEAD_INIT(g_socket_poll_wq);

/* ================================================================
 * socketfs ops
 * ================================================================ */

/**
 * @brief socket poll — VFS 回调
 *
 * 根据 netconn state 判断就绪:
 *   LISTEN    → POLLIN (有新连接)
 *   CONNECT   → POLLIN | POLLOUT
 *   CLOSE     → POLLIN | POLLHUP
 */
static int socket_poll(void *fs_priv, mk_vfs_file_t *file, int events)
{
    struct netconn *conn = (struct netconn *)file->priv;
    int revents = 0;

    (void)fs_priv;
    if (!conn) return 0;

    switch (conn->state) {
    case NETCONN_LISTEN:
        if (events & POLLIN)  revents |= POLLIN;
        break;
    case NETCONN_CONNECT:
        if (events & POLLIN)  revents |= POLLIN;
        if (events & POLLOUT) revents |= POLLOUT;
        break;
    case NETCONN_WRITE:
        if (events & POLLOUT) revents |= POLLOUT;
        if (events & POLLIN)  revents |= POLLIN;
        break;
    case NETCONN_CLOSE:
        revents |= POLLIN | POLLHUP;
        break;
    case NETCONN_NONE:
    default:
        /* 未绑定/未连接: UDP 始终可写 (可在 sendto 时隐式绑定) */
        if (events & POLLOUT) revents |= POLLOUT;
        break;
    }

    return revents;
}

/**
 * @brief socket close — VFS 回调
 */
static int socket_close(void *fs_priv, mk_vfs_file_t *file)
{
    struct netconn *conn = (struct netconn *)file->priv;

    (void)fs_priv;
    if (conn) {
        netconn_close(conn);
        netconn_delete(conn);
        file->priv = NULL;
    }
    /* file 由 VFS 释放或我们手动释放 */
    return 0;
}

static const mk_vfs_fs_ops_t g_socket_ops = {
    .open  = NULL,       /* 不用: 通过 mk_socket_fd_create 直接分配 */
    .close = socket_close,
    .poll  = socket_poll,
    .read  = NULL,       /* socket 用 send/recv，不走 VFS read/write */
    .write = NULL,
};

/* ================================================================
 * Public API
 * ================================================================ */

int mk_socket_vfs_init(void)
{
    if (g_socket_vfs_ready) return 0;

    mk_vfs_node_init(&g_socket_node, "socket", MK_VFS_NODE_CHARDEV);
    g_socket_node.ops = &g_socket_ops;
    g_socket_vfs_ready = TRUE;
    return 0;
}

int mk_socket_fd_create(struct netconn *conn, int domain, int type, int protocol)
{
    mk_vfs_file_t *file;
    int fd;

    (void)domain; (void)type; (void)protocol;

    if (!g_socket_vfs_ready) mk_socket_vfs_init();
    if (!conn) return -EINVAL;

    file = (mk_vfs_file_t *)mk_kmem_alloc(sizeof(mk_vfs_file_t));
    if (!file) return -ENOMEM;
    memset(file, 0, sizeof(*file));

    /* 初始化 file (对标 vfs_do_open: 创建引用 + fd 槽位引用 = 2) */
    file->node    = &g_socket_node;
    file->priv    = conn;
    file->poll_wq = &g_socket_poll_wq;
    mk_mutex_init(&file->lock);
    mk_ref_counter_init(&file->ref);
    mk_ref_counter_inc(&file->ref);  /* 创建引用 (=1)；fd 槽位引用由 vfs_fd_alloc_inner 自动 +1 */
    mk_vfs_node_ref_inc(&g_socket_node);  /* 节点引用，供 fdtable_destroy 对称释放 */

    fd = mk_vfs_fd_alloc(file);
    if (fd < 0) {
        mk_kmem_free(file);
        return fd;
    }

    return fd;
}

struct netconn *mk_socket_fd_to_netconn(int fd)
{
    mk_vfs_file_t *file = mk_vfs_fd_get(fd);
    if (!file || file->node != &g_socket_node)
        return NULL;
    return (struct netconn *)file->priv;
}

void mk_socket_vfs_poll_notify(void)
{
    mk_poll_waiter_t *pw, *tmp;
    mword_t s = mk_cpulock_lock();

    mk_slist_foreach_safe(pw, tmp, &g_socket_poll_wq, node) {
        if (pw->thread) {
            mk_thread_signal_wakeup(pw->thread);
        }
    }

    mk_cpulock_set(s);
}
