/**
 * @file socket.h
 * @brief POSIX Socket API — 用户态包装
 *
 * 通过 SYS_socket / SYS_bind / ... 系统调用映射到内核 lwIP netconn API。
 * Socket fd 独立于 VFS fd，范围 [0, NET_NUM_SOCKETS)。
 */

#pragma once

#include <syscall.h>
#include <sys/select.h>
#include <stddef.h>
#include <errno.h>

/* ---- 地址族 ---- */
#define AF_UNSPEC       0
#define AF_INET         2
#define AF_INET6        10

/* ---- Socket 类型 ---- */
#define SOCK_STREAM     1       /** TCP */
#define SOCK_DGRAM      2       /** UDP */
#define SOCK_RAW        3       /** RAW */

/* ---- 协议 ---- */
#define IPPROTO_IP      0
#define IPPROTO_ICMP    1
#define IPPROTO_TCP     6
#define IPPROTO_UDP     17
#define IPPROTO_IPV6    41
#define IPPROTO_ICMPV6  58
#define IPPROTO_RAW     255

/* ---- Socket 选项级别 ---- */
#define SOL_SOCKET      0xfff

/* ---- Socket 选项 (SOL_SOCKET) ---- */
#define SO_REUSEADDR    2
#define SO_KEEPALIVE    9
#define SO_BROADCAST    6
#define SO_RCVTIMEO     20
#define SO_SNDTIMEO     21
#define SO_RCVBUF       8
#define SO_SNDBUF       7
#define SO_ERROR        4

/* ---- send/recv flags ---- */
#define MSG_DONTWAIT    0x40
#define MSG_PEEK        0x02
#define MSG_MORE        0x8000

/* ---- shutdown how ---- */
#define SHUT_RD         0
#define SHUT_WR         1
#define SHUT_RDWR       2

/* ---- 类型定义 ---- */
typedef unsigned short sa_family_t;
typedef unsigned int   socklen_t;

struct sockaddr {
    sa_family_t sa_family;
    char        sa_data[14];
};

struct in_addr {
    unsigned int s_addr;
};

struct sockaddr_in {
    sa_family_t    sin_family;   /** AF_INET */
    unsigned short sin_port;     /** 网络字节序 */
    struct in_addr sin_addr;
    char           sin_zero[8];
};

/** IPv6 地址 (16 字节) */
struct in6_addr {
    unsigned char s6_addr[16];
};

/** IPv6 socket 地址 */
struct sockaddr_in6 {
    sa_family_t     sin6_family;   /** AF_INET6 */
    unsigned short  sin6_port;     /** 网络字节序端口 */
    unsigned int    sin6_flowinfo; /** flow info */
    struct in6_addr sin6_addr;     /** IPv6 地址 */
    unsigned int    sin6_scope_id; /** scope id */
};

struct sockaddr_storage {
    sa_family_t ss_family;
    char        __pad[126];
    unsigned long __align;
};

/* ---- POSIX 别名 ---- */
#define SYS_socket      SYSCALL_SOCKET
#define SYS_bind        SYSCALL_BIND
#define SYS_listen      SYSCALL_LISTEN
#define SYS_accept      SYSCALL_ACCEPT
#define SYS_connect     SYSCALL_CONNECT
#define SYS_send        SYSCALL_SEND
#define SYS_recv        SYSCALL_RECV
#define SYS_sendto      SYSCALL_SENDTO
#define SYS_recvfrom    SYSCALL_RECVFROM
#define SYS_shutdown    SYSCALL_SHUTDOWN
#define SYS_getsockopt  SYSCALL_GETSOCKOPT
#define SYS_setsockopt  SYSCALL_SETSOCKOPT
#define SYS_getpeername SYSCALL_GETPEERNAME
#define SYS_getsockname SYSCALL_GETSOCKNAME

/* ================================================================
 * Socket API 内联包装
 * ================================================================ */

static inline int socket(int domain, int type, int protocol)
{
    long r = __syscall(SYS_socket, (long)domain, (long)type, (long)protocol);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen)
{
    long r = __syscall(SYS_bind, (long)sockfd, (long)addr, (long)addrlen);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int listen(int sockfd, int backlog)
{
    long r = __syscall(SYS_listen, (long)sockfd, (long)backlog, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int accept(int sockfd, struct sockaddr *addr, socklen_t *addrlen)
{
    long r = __syscall(SYS_accept, (long)sockfd, (long)addr, (long)addrlen);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int connect(int sockfd, const struct sockaddr *addr, socklen_t addrlen)
{
    long r = __syscall(SYS_connect, (long)sockfd, (long)addr, (long)addrlen);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline ssize_t send(int sockfd, const void *buf, size_t len, int flags)
{
    long r = __syscall4(SYS_send, (long)sockfd, (long)buf, (long)len, (long)flags);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (ssize_t)r;
}

static inline ssize_t recv(int sockfd, void *buf, size_t len, int flags)
{
    long r = __syscall4(SYS_recv, (long)sockfd, (long)buf, (long)len, (long)flags);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (ssize_t)r;
}

/* ---- sendto/recvfrom 打包参数 (用户态 → 内核 copy) ---- */
struct _sendto_args {
    const void         *buf;
    size_t              len;
    int                 flags;
    const struct sockaddr *addr;
    socklen_t           addrlen;
};

struct _recvfrom_args {
    void           *buf;
    size_t          len;
    int             flags;
    struct sockaddr *addr;
    socklen_t       *addrlen;
};

static inline ssize_t sendto(int sockfd, const void *buf, size_t len, int flags,
                              const struct sockaddr *dest_addr, socklen_t addrlen)
{
    struct _sendto_args args;
    args.buf     = buf;
    args.len     = len;
    args.flags   = flags;
    args.addr    = dest_addr;
    args.addrlen = addrlen;
    long r = __syscall(SYS_sendto, (long)sockfd, (long)&args, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (ssize_t)r;
}

static inline ssize_t recvfrom(int sockfd, void *buf, size_t len, int flags,
                                struct sockaddr *src_addr, socklen_t *addrlen)
{
    struct _recvfrom_args args;
    args.buf     = buf;
    args.len     = len;
    args.flags   = flags;
    args.addr    = src_addr;
    args.addrlen = addrlen;
    long r = __syscall(SYS_recvfrom, (long)sockfd, (long)&args, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (ssize_t)r;
}

static inline int shutdown(int sockfd, int how)
{
    long r = __syscall(SYS_shutdown, (long)sockfd, (long)how, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/* ---- getsockopt/setsockopt 打包参数 ---- */
struct _sockopt_args {
    const void *optval;
    socklen_t   optlen;
    socklen_t  *optlen_out;
};

static inline int getsockopt(int sockfd, int level, int optname,
                              void *optval, socklen_t *optlen)
{
    struct _sockopt_args args;
    args.optval     = optval;
    args.optlen     = optlen ? *optlen : 0;
    args.optlen_out = optlen;
    long r = __syscall4(SYS_getsockopt, (long)sockfd, (long)level,
                        (long)optname, (long)&args);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int setsockopt(int sockfd, int level, int optname,
                              const void *optval, socklen_t optlen)
{
    struct _sockopt_args args;
    args.optval     = optval;
    args.optlen     = optlen;
    args.optlen_out = NULL;
    long r = __syscall4(SYS_setsockopt, (long)sockfd, (long)level,
                        (long)optname, (long)&args);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int getpeername(int sockfd, struct sockaddr *addr, socklen_t *addrlen)
{
    long r = __syscall(SYS_getpeername, (long)sockfd, (long)addr, (long)addrlen);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

static inline int getsockname(int sockfd, struct sockaddr *addr, socklen_t *addrlen)
{
    long r = __syscall(SYS_getsockname, (long)sockfd, (long)addr, (long)addrlen);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 关闭 socket (仅用于 socket fd，不用于 VFS fd)
 */
static inline int closesocket(int sockfd)
{
    return shutdown(sockfd, SHUT_RDWR);
}
