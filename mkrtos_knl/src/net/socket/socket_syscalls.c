/**
 * @file socket_syscalls.c
 * @brief POSIX Socket syscalls — VFS fd 集成 + uaccess 保护
 */

#include "socket_vfs.h"

#include <err.h>
#include <string.h>
#include <printk.h>
#include <task.h>
#include <uaccess.h>
#include <asm/thread_arch.h>

#include "lwip/api.h"
#include "lwip/ip_addr.h"
#include "lwip/inet.h"

/* ---- SYSCALL_ARG ---- */
#define ARG0 ((entry)->ef_hard.rg0[0])
#define ARG1 ((entry)->ef_hard.rg0[1])
#define ARG2 ((entry)->ef_hard.rg0[2])
#define ARG3 ((entry)->ef_hard.rg0[3])

/* ---- POSIX Socket 类型 (LWIP_SOCKET=0) ---- */
typedef unsigned short sa_family_t;
typedef unsigned int   socklen_t;

#define AF_UNSPEC   0
#define AF_INET     2
#define AF_INET6    10
#define SOCK_STREAM 1
#define SOCK_DGRAM  2
#define SOCK_RAW    3
#define IPPROTO_IP  0
#define IPPROTO_TCP 6
#define IPPROTO_UDP 17
#define SHUT_RD     0
#define SHUT_WR     1
#define SHUT_RDWR   2
#define MSG_DONTWAIT 0x40
#define MSG_PEEK    0x02
#define MSG_MORE    0x8000
#define SOL_SOCKET  0xfff
#define SO_RCVTIMEO 20
#define SO_SNDTIMEO 21

struct sockaddr         { sa_family_t sa_family; char sa_data[14]; };
struct sockaddr_in      { sa_family_t sf; unsigned short sp; struct in_addr sa; char sz[8]; };
struct sockaddr_in6     { sa_family_t sf; unsigned short sp; unsigned int fl; struct in6_addr sa; unsigned int sc; };
struct sockaddr_storage { sa_family_t sf; char __pad[126]; unsigned long __align; };

/* 打包参数 (用户态传入, 需 uaccess 检查) */
struct sendto_args    { const void *buf; size_t len; int flags; const struct sockaddr *addr; socklen_t addrlen; };
struct recvfrom_args  { void *buf; size_t len; int flags; struct sockaddr *addr; socklen_t *addrlen; };
struct sockopt_args   { const void *optval; socklen_t optlen; socklen_t *optlen_out; };

/* ---- 地址转换 ---- */

static int sockaddr_to_ipaddr(const struct sockaddr *addr, socklen_t addrlen,
                              ip_addr_t *ipaddr, u16_t *port)
{
    if (!addr) return -EINVAL;
    if (addr->sa_family == AF_INET) {
        const struct sockaddr_in *sin;
        if (addrlen < (socklen_t)sizeof(struct sockaddr_in)) return -EINVAL;
        sin = (const struct sockaddr_in *)addr;
        ip_addr_set_ip4_u32(ipaddr, sin->sa.s_addr);
        *port = lwip_ntohs(sin->sp);
        return 0;
    }
#ifdef CONFIG_NET_IPV6
    if (addr->sa_family == AF_INET6) {
        const struct sockaddr_in6 *sin6; int i; ip6_addr_t *ip6; const u32_t *src;
        if (addrlen < (socklen_t)sizeof(struct sockaddr_in6)) return -EINVAL;
        sin6 = (const struct sockaddr_in6 *)addr;
        src = sin6->sa.un.u32_addr; ip6 = ip_2_ip6(ipaddr);
        for (i = 0; i < 4; i++) ip6->addr[i] = src[i];
        ip6_addr_clear_zone(ip6); IP_SET_TYPE_VAL(*ipaddr, IPADDR_TYPE_V6);
        *port = lwip_ntohs(sin6->sp);
        return 0;
    }
#endif
    return -EAFNOSUPPORT;
}

static int ipaddr_to_sockaddr(const ip_addr_t *ipaddr, u16_t port,
                              struct sockaddr *out_addr, socklen_t *out_len)
{
    if (IP_IS_V6(ipaddr)) {
#ifdef CONFIG_NET_IPV6
        struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)out_addr; int i;
        const ip6_addr_t *ip6 = ip_2_ip6(ipaddr);
        memset(sin6, 0, sizeof(*sin6));
        sin6->sf = AF_INET6; sin6->sp = lwip_htons(port);
        for (i = 0; i < 4; i++) sin6->sa.un.u32_addr[i] = ip6->addr[i];
        if (out_len) *out_len = sizeof(struct sockaddr_in6);
        return 0;
#else
        if (out_len) *out_len = 0; return -EAFNOSUPPORT;
#endif
    } else {
        struct sockaddr_in *sin = (struct sockaddr_in *)out_addr;
        memset(sin, 0, sizeof(*sin));
        sin->sf = AF_INET; sin->sp = lwip_htons(port);
        sin->sa.s_addr = ip_addr_get_ip4_u32(ipaddr);
        if (out_len) *out_len = sizeof(struct sockaddr_in);
        return 0;
    }
}

static long lwip_err_to_errno(err_t err)
{
    switch (err) {
    case ERR_OK: return 0;       case ERR_MEM: return -ENOMEM;
    case ERR_BUF: return -ENOBUFS; case ERR_TIMEOUT: return -ETIMEDOUT;
    case ERR_RTE: return -ENETUNREACH; case ERR_VAL: return -EINVAL;
    case ERR_WOULDBLOCK: return -EAGAIN; case ERR_USE: return -EADDRINUSE;
    case ERR_ALREADY: return -EALREADY; case ERR_ISCONN: return -EISCONN;
    case ERR_CONN: return -ECONNREFUSED; case ERR_IF: return -ENETDOWN;
    case ERR_ABRT: return -ECONNABORTED; case ERR_RST: return -ECONNRESET;
    case ERR_CLSD: return -ENOTCONN; case ERR_ARG: return -EINVAL;
    default: return -EIO;
    }
}

static int socktype_to_netconn_type(int type, enum netconn_type *nctype)
{
    switch (type) {
    case SOCK_STREAM: *nctype = NETCONN_TCP; return 0;
    case SOCK_DGRAM:  *nctype = NETCONN_UDP; return 0;
    case SOCK_RAW:    *nctype = NETCONN_RAW; return 0;
    default:          return -ESOCKTNOSUPPORT;
    }
}

/* ================================================================
 * Syscall Handlers
 * ================================================================ */

long sys_socket(entry_frame_t *entry)
{
    int domain   = (int)ARG0;
    int type     = (int)ARG1;
    int protocol = (int)ARG2;
    enum netconn_type nctype; struct netconn *conn; int fd, ret;

    if (domain != AF_INET
#ifdef CONFIG_NET_IPV6
        && domain != AF_INET6
#endif
        ) return -EAFNOSUPPORT;

    ret = socktype_to_netconn_type(type, &nctype);
    if (ret < 0) return ret;

    conn = netconn_new_with_proto_and_callback(nctype, (u8_t)protocol, NULL);
    if (!conn) return -ENOMEM;

    fd = mk_socket_fd_create(conn, domain, type, protocol);
    if (fd < 0) { netconn_delete(conn); return fd; }
    return fd;
}

long sys_bind(entry_frame_t *entry)
{
    int fd = (int)ARG0;
    struct sockaddr *u_addr = (struct sockaddr *)(umword_t)ARG1;
    socklen_t addrlen = (socklen_t)ARG2;
    struct netconn *conn = mk_socket_fd_to_netconn(fd);
    struct sockaddr_storage ss; ip_addr_t ipaddr; u16_t port; int ret;

    if (!conn) return -ENOTSOCK;
    if (!u_addr || addrlen < (socklen_t)sizeof(struct sockaddr)) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, u_addr, addrlen)) return -EFAULT;
    if (addrlen > (socklen_t)sizeof(ss)) addrlen = sizeof(ss);
    memcpy(&ss, u_addr, addrlen);

    ret = sockaddr_to_ipaddr((struct sockaddr *)&ss, addrlen, &ipaddr, &port);
    if (ret < 0) return ret;
    return lwip_err_to_errno(netconn_bind(conn, &ipaddr, port));
}

long sys_listen(entry_frame_t *entry)
{
    int fd = (int)ARG0, backlog = (int)ARG1;
    struct netconn *conn = mk_socket_fd_to_netconn(fd);
    if (!conn) return -ENOTSOCK;
    if (backlog <= 0) backlog = 1;
    return lwip_err_to_errno(netconn_listen_with_backlog(conn, (u8_t)backlog));
}

long sys_accept(entry_frame_t *entry)
{
    int fd = (int)ARG0;
    struct sockaddr *u_addr = (struct sockaddr *)(umword_t)ARG1;
    socklen_t *u_addrlen = (socklen_t *)(umword_t)ARG2;
    struct netconn *conn = mk_socket_fd_to_netconn(fd), *new_conn;
    int new_fd;

    if (!conn) return -ENOTSOCK;

    /* access_ok 必须在 netconn_accept 之前校验，避免阻塞后才发现地址无效 */
    if (u_addr && mk_access_ok(VERIFY_WRITE, u_addr, sizeof(struct sockaddr_in6)))
        return -EFAULT;
    if (u_addrlen && mk_access_ok(VERIFY_WRITE, u_addrlen, sizeof(socklen_t)))
        return -EFAULT;

    err_t err = netconn_accept(conn, &new_conn);
    if (err != ERR_OK) return lwip_err_to_errno(err);

    new_fd = mk_socket_fd_create(new_conn, AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (new_fd < 0) { netconn_delete(new_conn); return new_fd; }

    if (u_addr) {
        ip_addr_t peer_ip; u16_t peer_port; socklen_t alen;
        netconn_getaddr(new_conn, &peer_ip, &peer_port, 0);
        ipaddr_to_sockaddr(&peer_ip, peer_port, (struct sockaddr *)u_addr, &alen);
        if (u_addrlen)
            memcpy(u_addrlen, &alen, sizeof(socklen_t));
    }
    return new_fd;
}

long sys_connect(entry_frame_t *entry)
{
    int fd = (int)ARG0;
    struct sockaddr *u_addr = (struct sockaddr *)(umword_t)ARG1;
    socklen_t addrlen = (socklen_t)ARG2;
    struct netconn *conn = mk_socket_fd_to_netconn(fd);
    struct sockaddr_storage ss; ip_addr_t ipaddr; u16_t port; int ret;

    if (!conn) return -ENOTSOCK;
    if (!u_addr || addrlen < (socklen_t)sizeof(struct sockaddr)) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, u_addr, addrlen)) return -EFAULT;
    if (addrlen > (socklen_t)sizeof(ss)) addrlen = sizeof(ss);
    memcpy(&ss, u_addr, addrlen);

    ret = sockaddr_to_ipaddr((struct sockaddr *)&ss, addrlen, &ipaddr, &port);
    if (ret < 0) return ret;
    return lwip_err_to_errno(netconn_connect(conn, &ipaddr, port));
}

long sys_send(entry_frame_t *entry)
{
    int fd = (int)ARG0;
    const void *buf = (const void *)(umword_t)ARG1;
    size_t len = (size_t)ARG2;
    int flags = (int)ARG3;
    struct netconn *conn = mk_socket_fd_to_netconn(fd);
    err_t err;

    if (!conn) return -ENOTSOCK;
    if (!buf || !len) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, buf, len)) return -EFAULT;

    if (conn->type == NETCONN_TCP) {
        u8_t wf = NETCONN_COPY;
        if (flags & MSG_DONTWAIT) wf |= NETCONN_DONTBLOCK;
        if (flags & MSG_MORE)     wf |= NETCONN_MORE;
        err = netconn_write(conn, buf, len, wf);
    } else {
        struct netbuf *nbuf = netbuf_new(); void *payload;
        if (!nbuf) return -ENOMEM;
        payload = netbuf_alloc(nbuf, (u16_t)len);
        if (!payload) { netbuf_delete(nbuf); return -ENOMEM; }
        memcpy(payload, buf, len);
        err = netconn_send(conn, nbuf);
        netbuf_delete(nbuf);
    }
    if (err != ERR_OK) return lwip_err_to_errno(err);
    return (long)len;
}

long sys_recv(entry_frame_t *entry)
{
    int fd = (int)ARG0;
    void *buf = (void *)(umword_t)ARG1;
    size_t len = (size_t)ARG2;
    struct netconn *conn = mk_socket_fd_to_netconn(fd);
    struct netbuf *nbuf; size_t copied;

    if (!conn) return -ENOTSOCK;
    if (!buf || !len) return -EINVAL;
    if (mk_access_ok(VERIFY_WRITE, buf, len)) return -EFAULT;

    err_t err = netconn_recv(conn, &nbuf);
    if (err != ERR_OK) return lwip_err_to_errno(err);

    copied = netbuf_copy(nbuf, buf, (u16_t)len);
    netbuf_delete(nbuf);
    return (long)copied;
}

long sys_sendto(entry_frame_t *entry)
{
    int fd = (int)ARG0;
    struct sendto_args *u_args = (struct sendto_args *)(umword_t)ARG1;
    struct netconn *conn = mk_socket_fd_to_netconn(fd);
    struct sendto_args args; ip_addr_t ipaddr; u16_t port; int ret;

    if (!conn) return -ENOTSOCK;
    if (!u_args) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, u_args, sizeof(args))) return -EFAULT;
    memcpy(&args, u_args, sizeof(args));
    if (!args.buf || !args.len) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, args.buf, args.len)) return -EFAULT;

    if (args.addr) {
        struct sockaddr_storage ss; socklen_t alen = args.addrlen;
        if (alen > (socklen_t)sizeof(ss)) alen = sizeof(ss);
        if (mk_access_ok(VERIFY_READ, args.addr, alen)) return -EFAULT;
        memcpy(&ss, args.addr, alen);
        ret = sockaddr_to_ipaddr((struct sockaddr *)&ss, alen, &ipaddr, &port);
        if (ret < 0) return ret;
    } else {
        ip_addr_set_any(IPADDR_TYPE_V4, &ipaddr); port = 0;
    }

    struct netbuf *nbuf = netbuf_new(); void *payload;
    if (!nbuf) return -ENOMEM;
    payload = netbuf_alloc(nbuf, (u16_t)args.len);
    if (!payload) { netbuf_delete(nbuf); return -ENOMEM; }
    memcpy(payload, args.buf, args.len);

    err_t err = netconn_sendto(conn, nbuf, &ipaddr, port);
    netbuf_delete(nbuf);
    if (err != ERR_OK) return lwip_err_to_errno(err);
    return (long)args.len;
}

long sys_recvfrom(entry_frame_t *entry)
{
    int fd = (int)ARG0;
    struct recvfrom_args *u_args = (struct recvfrom_args *)(umword_t)ARG1;
    struct netconn *conn = mk_socket_fd_to_netconn(fd);
    struct recvfrom_args args; struct netbuf *nbuf; size_t copied;

    if (!conn) return -ENOTSOCK;
    if (!u_args) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, u_args, sizeof(args))) return -EFAULT;
    memcpy(&args, u_args, sizeof(args));
    if (!args.buf || !args.len) return -EINVAL;
    if (mk_access_ok(VERIFY_WRITE, args.buf, args.len)) return -EFAULT;
    /* addr/addrlen 检查必须在 netconn_recv 之前 */
    if (args.addr && mk_access_ok(VERIFY_WRITE, args.addr, sizeof(struct sockaddr_in6))) return -EFAULT;
    if (args.addrlen && mk_access_ok(VERIFY_WRITE, args.addrlen, sizeof(socklen_t))) return -EFAULT;

    err_t err = netconn_recv(conn, &nbuf);
    if (err != ERR_OK) return lwip_err_to_errno(err);

    copied = netbuf_copy(nbuf, args.buf, (u16_t)args.len);

    if (args.addr && nbuf) {
        socklen_t alen;
        ipaddr_to_sockaddr(netbuf_fromaddr(nbuf), netbuf_fromport(nbuf), args.addr, &alen);
        if (args.addrlen)
            memcpy(args.addrlen, &alen, sizeof(socklen_t));
    }
    netbuf_delete(nbuf);
    return (long)copied;
}

long sys_shutdown(entry_frame_t *entry)
{
    int fd = (int)ARG0, how = (int)ARG1;
    struct netconn *conn = mk_socket_fd_to_netconn(fd);
    if (!conn) return -ENOTSOCK;

    /* netconn_shutdown(rx, tx): 转换为布尔 */
    u8_t shut_rx = (u8_t)((how == SHUT_RD || how == SHUT_RDWR) ? 1 : 0);
    u8_t shut_tx = (u8_t)((how == SHUT_WR || how == SHUT_RDWR) ? 1 : 0);
    err_t err = netconn_shutdown(conn, shut_rx, shut_tx);
    mk_vfs_close(fd);
    return lwip_err_to_errno(err);
}

long sys_getsockopt(entry_frame_t *entry)
{
    int fd = (int)ARG0, level = (int)ARG1, optname = (int)ARG2;
    struct sockopt_args *u_args = (struct sockopt_args *)(umword_t)ARG3;
    struct sockopt_args args; struct netconn *conn = mk_socket_fd_to_netconn(fd); int val;

    if (!conn) return -ENOTSOCK;
    if (!u_args) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, u_args, sizeof(args))) return -EFAULT;
    memcpy(&args, u_args, sizeof(args));
    if (level != SOL_SOCKET) return -ENOPROTOOPT;

    switch (optname) {
    case SO_RCVTIMEO:
        val = netconn_get_recvtimeout(conn);
        if (args.optval) {
            if (mk_access_ok(VERIFY_WRITE, args.optval, sizeof(val))) return -EFAULT;
            memcpy((void *)args.optval, &val, sizeof(val));
        }
        if (args.optlen_out) {
            socklen_t s = sizeof(val);
            if (mk_access_ok(VERIFY_WRITE, args.optlen_out, sizeof(socklen_t))) return -EFAULT;
            memcpy(args.optlen_out, &s, sizeof(socklen_t));
        }
        return 0;
    case SO_SNDTIMEO:
        val = netconn_get_sendtimeout(conn);
        if (args.optval) {
            if (mk_access_ok(VERIFY_WRITE, args.optval, sizeof(val))) return -EFAULT;
            memcpy((void *)args.optval, &val, sizeof(val));
        }
        if (args.optlen_out) {
            socklen_t s = sizeof(val);
            if (mk_access_ok(VERIFY_WRITE, args.optlen_out, sizeof(socklen_t))) return -EFAULT;
            memcpy(args.optlen_out, &s, sizeof(socklen_t));
        }
        return 0;
    default: return -ENOPROTOOPT;
    }
}

long sys_setsockopt(entry_frame_t *entry)
{
    int fd = (int)ARG0, level = (int)ARG1, optname = (int)ARG2;
    struct sockopt_args *u_args = (struct sockopt_args *)(umword_t)ARG3;
    struct sockopt_args args; struct netconn *conn = mk_socket_fd_to_netconn(fd); int val;

    if (!conn) return -ENOTSOCK;
    if (!u_args) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, u_args, sizeof(args))) return -EFAULT;
    memcpy(&args, u_args, sizeof(args));
    if (level != SOL_SOCKET) return -ENOPROTOOPT;

    switch (optname) {
    case SO_RCVTIMEO:
        if (!args.optval) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, args.optval, sizeof(val))) return -EFAULT;
        memcpy(&val, args.optval, sizeof(val));
        netconn_set_recvtimeout(conn, val);
        return 0;
    case SO_SNDTIMEO:
        if (!args.optval) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, args.optval, sizeof(val))) return -EFAULT;
        memcpy(&val, args.optval, sizeof(val));
        netconn_set_sendtimeout(conn, val);
        return 0;
    default: return -ENOPROTOOPT;
    }
}

long sys_getpeername(entry_frame_t *entry)
{
    int fd = (int)ARG0;
    struct sockaddr *u_addr = (struct sockaddr *)(umword_t)ARG1;
    socklen_t *u_addrlen = (socklen_t *)(umword_t)ARG2;
    struct netconn *conn = mk_socket_fd_to_netconn(fd);

    if (!conn) return -ENOTSOCK;
    if (!u_addr) return -EINVAL;
    if (mk_access_ok(VERIFY_WRITE, u_addr, sizeof(struct sockaddr_in6))) return -EFAULT;

    ip_addr_t ipaddr; u16_t port;
    err_t err = netconn_getaddr(conn, &ipaddr, &port, 0);
    if (err != ERR_OK) return lwip_err_to_errno(err);

    socklen_t alen;
    ipaddr_to_sockaddr(&ipaddr, port, u_addr, &alen);
    if (u_addrlen) {
        if (mk_access_ok(VERIFY_WRITE, u_addrlen, sizeof(socklen_t))) return -EFAULT;
        memcpy(u_addrlen, &alen, sizeof(socklen_t));
    }
    return 0;
}

long sys_getsockname(entry_frame_t *entry)
{
    int fd = (int)ARG0;
    struct sockaddr *u_addr = (struct sockaddr *)(umword_t)ARG1;
    socklen_t *u_addrlen = (socklen_t *)(umword_t)ARG2;
    struct netconn *conn = mk_socket_fd_to_netconn(fd);

    if (!conn) return -ENOTSOCK;
    if (!u_addr) return -EINVAL;
    if (mk_access_ok(VERIFY_WRITE, u_addr, sizeof(struct sockaddr_in6))) return -EFAULT;

    ip_addr_t ipaddr; u16_t port;
    err_t err = netconn_getaddr(conn, &ipaddr, &port, 1);
    if (err != ERR_OK) return lwip_err_to_errno(err);

    socklen_t alen;
    ipaddr_to_sockaddr(&ipaddr, port, u_addr, &alen);
    if (u_addrlen) {
        if (mk_access_ok(VERIFY_WRITE, u_addrlen, sizeof(socklen_t))) return -EFAULT;
        memcpy(u_addrlen, &alen, sizeof(socklen_t));
    }
    return 0;
}

long sys_select(entry_frame_t *entry)
{
    (void)entry;
    return -ENOSYS;
}
