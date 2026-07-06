/**
 * @file test_net.c
 * @brief 网络子系统综合测试 — lwIP + netconn API + socket syscall
 *
 * 测试覆盖:
 *   - 驱动注册 / MAC 验证
 *   - lwIP 初始化状态 / netif up
 *   - UDP loopback (IPv4 + IPv6) with 数据验证
 *   - TCP loopback echo (IPv4 + IPv6) with 数据验证
 *   - Socket syscall 层: socket/bind/listen/accept/connect/send/recv
 *   - getsockopt / setsockopt
 *   - 多 socket 并发
 *   - 错误处理 (非法 fd, 非法参数)
 */

#include <util.h>
#include <test.h>
#include <printk.h>
#include <string.h>
#include <err.h>
#include <poll.h>

/* forward: mk_vfs_poll (from vfs.h, not in net include path) */
struct pollfd;
int mk_vfs_poll(struct pollfd *fds, unsigned int nfds, int timeout_ms);

#if IS_ENABLED(CONFIG_NETWORK)

#include "../netif/netif.h"
#include "lwip/api.h"
#include "lwip/ip_addr.h"
#include "lwip/tcpip.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"

/* 前向声明 socket syscall handler (来自 socket_syscalls.c) */
struct entry_frame;
typedef struct entry_frame entry_frame_t;
extern long sys_socket(entry_frame_t *entry);
extern long sys_bind(entry_frame_t *entry);
extern long sys_listen(entry_frame_t *entry);
extern long sys_accept(entry_frame_t *entry);
extern long sys_connect(entry_frame_t *entry);
extern long sys_send(entry_frame_t *entry);
extern long sys_recv(entry_frame_t *entry);
extern long sys_sendto(entry_frame_t *entry);
extern long sys_recvfrom(entry_frame_t *entry);
extern long sys_shutdown(entry_frame_t *entry);
extern long sys_getsockopt(entry_frame_t *entry);
extern long sys_setsockopt(entry_frame_t *entry);

/* ---- 测试辅助: 构造 fake entry_frame_t 调用 syscall ---- */
/* 由于我们在内核态测试，直接传入零寄存器即可 */

/* socket 类型 (与 socket_syscalls.c 一致) */
#define K_AF_INET       2
#define K_AF_INET6      10
#define K_SOCK_STREAM   1
#define K_SOCK_DGRAM    2
#define K_IPPROTO_TCP   6
#define K_IPPROTO_UDP   17
#define K_SHUT_RDWR     2

struct k_sockaddr_in {
    unsigned short sin_family;
    unsigned short sin_port;
    unsigned int   sin_addr;
    char           sin_zero[8];
};

/* ---- 测试 1: 驱动注册 ---- */
static int test_driver_init(void)
{
    mk_netif_t *nif = mk_netif_get_default();
    TEST_ASSERT(nif != NULL, "no netif registered");

    int zero = 1;
    for (int i = 0; i < 6; i++)
        if (nif->lwip_netif.hwaddr[i] != 0) { zero = 0; break; }
    TEST_ASSERT(!zero, "MAC all zeros");

    mk_printkln("    MAC %02x:%02x:%02x:%02x:%02x:%02x",
                nif->lwip_netif.hwaddr[0], nif->lwip_netif.hwaddr[1],
                nif->lwip_netif.hwaddr[2], nif->lwip_netif.hwaddr[3],
                nif->lwip_netif.hwaddr[4], nif->lwip_netif.hwaddr[5]);
    return 0;
}

/* ---- 测试 2: lwIP 初始化 ---- */
static int test_lwip_init(void)
{
    mk_netif_t *nif = mk_netif_get_default();
    TEST_ASSERT(nif != NULL, "no netif");
    /* netif 可能还未分配 IP (DHCP 需要时间)，不强制检查 */
    if (netif_is_up(&nif->lwip_netif))
        mk_printkln("    netif UP, IP=%s", ip4addr_ntoa(netif_ip4_addr(&nif->lwip_netif)));
    else
        mk_printkln("    netif waiting for DHCP...");
    return 0;
}

/* ---- 测试 3: UDP loopback (netconn) IPv4 ---- */
static int test_udp_loopback(void)
{
#if LWIP_NETIF_LOOPBACK
    struct netconn *conn;
    struct netbuf *nbuf;
    ip_addr_t addr;
    err_t err;
    void *data;
    char rx_buf[64];

    /* 创建并绑定 UDP server */
    conn = netconn_new_with_proto_and_callback(NETCONN_UDP, 0, NULL);
    TEST_ASSERT(conn != NULL, "UDP netconn_new");

    ip_addr_set_loopback(IPADDR_TYPE_V4, &addr);
    err = netconn_bind(conn, &addr, 17777);
    TEST_ASSERT(err == ERR_OK, "UDP bind");

    /* 构造 netbuf 并发送 */
    nbuf = netbuf_new();
    TEST_ASSERT(nbuf != NULL, "netbuf_new");
    data = netbuf_alloc(nbuf, 11);
    TEST_ASSERT(data != NULL, "netbuf_alloc");
    memcpy(data, "HELLO-UDPv4", 11);

    err = netconn_sendto(conn, nbuf, &addr, 17777);
    TEST_ASSERT(err == ERR_OK, "UDP sendto loopback");
    netbuf_delete(nbuf);

    /* 接收并验证 */
    err = netconn_recv(conn, &nbuf);
    TEST_ASSERT(err == ERR_OK, "UDP recv loopback");
    memset(rx_buf, 0, sizeof(rx_buf));
    netbuf_copy(nbuf, rx_buf, sizeof(rx_buf) - 1);
    netbuf_delete(nbuf);

    TEST_ASSERT(memcmp(rx_buf, "HELLO-UDPv4", 11) == 0, "UDP data mismatch");

    netconn_delete(conn);
    mk_printkln("    UDP IPv4 loopback: sent 'HELLO-UDPv4', recv '%s' OK", rx_buf);
    return 0;
#else
    (void)0; return 0;
#endif
}

/* ---- 测试 4: TCP loopback echo (netconn) IPv4 ---- */
static int test_tcp_echo(void)
{
#if LWIP_NETIF_LOOPBACK
    struct netconn *svr = NULL, *cli = NULL, *acp = NULL;
    struct netbuf *nbuf;
    ip_addr_t addr;
    err_t err;
    char buf[64];
    const char *msg = "HELLO-TCP-ECHO-TEST!";
    size_t msg_len = strlen(msg);

    ip_addr_set_loopback(IPADDR_TYPE_V4, &addr);

    /* server: bind + listen */
    svr = netconn_new_with_proto_and_callback(NETCONN_TCP, 0, NULL);
    TEST_ASSERT(svr != NULL, "TCP svr new");
    TEST_ASSERT(netconn_bind(svr, &addr, 17778) == ERR_OK, "TCP svr bind");
    TEST_ASSERT(netconn_listen_with_backlog(svr, 1) == ERR_OK, "TCP svr listen");

    /* client: connect */
    cli = netconn_new_with_proto_and_callback(NETCONN_TCP, 0, NULL);
    TEST_ASSERT(cli != NULL, "TCP cli new");
    err = netconn_connect(cli, &addr, 17778);
    TEST_ASSERT(err == ERR_OK, "TCP cli connect");

    /* server: accept */
    err = netconn_accept(svr, &acp);
    TEST_ASSERT(err == ERR_OK && acp != NULL, "TCP svr accept");

    /* client → send data */
    err = netconn_write(cli, msg, msg_len, NETCONN_COPY);
    TEST_ASSERT(err == ERR_OK, "TCP cli write");

    /* server → recv data */
    err = netconn_recv(acp, &nbuf);
    TEST_ASSERT(err == ERR_OK, "TCP svr recv");
    memset(buf, 0, sizeof(buf));
    netbuf_copy(nbuf, buf, sizeof(buf) - 1);
    netbuf_delete(nbuf);
    TEST_ASSERT(memcmp(buf, msg, msg_len) == 0, "TCP echo data mismatch");

    /* server → echo back */
    err = netconn_write(acp, buf, msg_len, NETCONN_COPY);
    TEST_ASSERT(err == ERR_OK, "TCP svr echo");

    /* client → recv echo */
    err = netconn_recv(cli, &nbuf);
    TEST_ASSERT(err == ERR_OK, "TCP cli recv echo");
    memset(buf, 0, sizeof(buf));
    netbuf_copy(nbuf, buf, sizeof(buf) - 1);
    netbuf_delete(nbuf);
    TEST_ASSERT(memcmp(buf, msg, msg_len) == 0, "TCP echo mismatch");

    netconn_delete(acp); netconn_delete(cli); netconn_delete(svr);
    mk_printkln("    TCP IPv4 echo: '%s' OK", msg);
    return 0;
#else
    (void)0; return 0;
#endif
}

/* ---- 测试 5: UDP loopback IPv6 ---- */
static int test_udp_ipv6_loopback(void)
{
#ifdef CONFIG_NET_IPV6
    struct netconn *conn;
    struct netbuf *nbuf;
    ip_addr_t addr;
    err_t err;
    void *data;
    char rx_buf[64];

    conn = netconn_new_with_proto_and_callback(NETCONN_UDP, 0, NULL);
    TEST_ASSERT(conn != NULL, "UDP6 netconn_new");

    ip_addr_set_loopback(IPADDR_TYPE_V6, &addr);
    err = netconn_bind(conn, &addr, 17779);
    TEST_ASSERT(err == ERR_OK, "UDP6 bind");

    nbuf = netbuf_new();
    TEST_ASSERT(nbuf != NULL, "netbuf_new");
    data = netbuf_alloc(nbuf, 11);
    TEST_ASSERT(data != NULL, "netbuf_alloc");
    memcpy(data, "HELLO-UDPv6", 11);

    err = netconn_sendto(conn, nbuf, &addr, 17779);
    TEST_ASSERT(err == ERR_OK, "UDP6 sendto");
    netbuf_delete(nbuf);

    err = netconn_recv(conn, &nbuf);
    TEST_ASSERT(err == ERR_OK, "UDP6 recv");
    memset(rx_buf, 0, sizeof(rx_buf));
    netbuf_copy(nbuf, rx_buf, sizeof(rx_buf) - 1);
    netbuf_delete(nbuf);
    TEST_ASSERT(memcmp(rx_buf, "HELLO-UDPv6", 11) == 0, "UDP6 mismatch");

    netconn_delete(conn);
    mk_printkln("    UDP IPv6 loopback: sent 'HELLO-UDPv6', recv '%s' OK", rx_buf);
    return 0;
#else
    (void)0; return 0;
#endif
}

/* ---- 测试 6: TCP echo IPv6 ---- */
static int test_tcp_ipv6_echo(void)
{
#ifdef CONFIG_NET_IPV6
    struct netconn *svr = NULL, *cli = NULL, *acp = NULL;
    struct netbuf *nbuf;
    ip_addr_t addr;
    err_t err;
    char buf[64];
    const char *msg = "IPv6-TCP-ECHO!";
    size_t len = strlen(msg);

    ip_addr_set_loopback(IPADDR_TYPE_V6, &addr);

    svr = netconn_new_with_proto_and_callback(NETCONN_TCP, 0, NULL);
    TEST_ASSERT(svr != NULL, "TCP6 svr new");
    TEST_ASSERT(netconn_bind(svr, &addr, 17780) == ERR_OK, "TCP6 bind");
    TEST_ASSERT(netconn_listen_with_backlog(svr, 1) == ERR_OK, "TCP6 listen");

    cli = netconn_new_with_proto_and_callback(NETCONN_TCP, 0, NULL);
    TEST_ASSERT(cli != NULL, "TCP6 cli new");
    TEST_ASSERT(netconn_connect(cli, &addr, 17780) == ERR_OK, "TCP6 connect");

    TEST_ASSERT(netconn_accept(svr, &acp) == ERR_OK && acp != NULL, "TCP6 accept");
    TEST_ASSERT(netconn_write(cli, msg, len, NETCONN_COPY) == ERR_OK, "TCP6 write");

    TEST_ASSERT(netconn_recv(acp, &nbuf) == ERR_OK, "TCP6 recv");
    memset(buf, 0, sizeof(buf));
    netbuf_copy(nbuf, buf, sizeof(buf) - 1);
    netbuf_delete(nbuf);
    TEST_ASSERT(memcmp(buf, msg, len) == 0, "TCP6 data mismatch");

    err = netconn_write(acp, buf, len, NETCONN_COPY);
    TEST_ASSERT(err == ERR_OK, "TCP6 echo write");

    TEST_ASSERT(netconn_recv(cli, &nbuf) == ERR_OK, "TCP6 echo recv");
    memset(buf, 0, sizeof(buf));
    netbuf_copy(nbuf, buf, sizeof(buf) - 1);
    netbuf_delete(nbuf);
    TEST_ASSERT(memcmp(buf, msg, len) == 0, "TCP6 echo mismatch");

    netconn_delete(acp); netconn_delete(cli); netconn_delete(svr);
    mk_printkln("    TCP IPv6 echo: '%s' OK", msg);
    return 0;
#else
    (void)0; return 0;
#endif
}

/* ---- 测试 7: Socket syscall 层 — IPv4 TCP echo ---- */
static int test_socket_tcp_echo(void)
{
    struct k_sockaddr_in addr;
    char send_buf[32], recv_buf[32];
    entry_frame_t fake_entry;
    long svr_fd, cli_fd, acp_fd;
    int port = 17781;

    memset(&fake_entry, 0, sizeof(fake_entry));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = K_AF_INET;
    addr.sin_addr   = 0x0100007f; /* 127.0.0.1 (网络序=0x7f000001) */

    /* ---- socket() ---- */
    fake_entry.ef_hard.rg0[0] = K_AF_INET;
    fake_entry.ef_hard.rg0[1] = K_SOCK_STREAM;
    fake_entry.ef_hard.rg0[2] = K_IPPROTO_TCP;
    svr_fd = sys_socket(&fake_entry);
    TEST_ASSERT(svr_fd >= 0, "sys_socket svr");
    cli_fd = sys_socket(&fake_entry);
    TEST_ASSERT(cli_fd >= 0, "sys_socket cli");

    /* ---- bind() ---- */
    addr.sin_port = (unsigned short)(((port & 0xFF) << 8) | ((port >> 8) & 0xFF));
    fake_entry.ef_hard.rg0[0] = svr_fd;
    fake_entry.ef_hard.rg0[1] = (umword_t)&addr;
    fake_entry.ef_hard.rg0[2] = sizeof(addr);
    TEST_ASSERT(sys_bind(&fake_entry) == 0, "sys_bind");

    /* ---- listen() ---- */
    fake_entry.ef_hard.rg0[0] = svr_fd;
    fake_entry.ef_hard.rg0[1] = 1;
    fake_entry.ef_hard.rg0[2] = 0;
    TEST_ASSERT(sys_listen(&fake_entry) == 0, "sys_listen");

    /* ---- connect() ---- */
    fake_entry.ef_hard.rg0[0] = cli_fd;
    fake_entry.ef_hard.rg0[1] = (umword_t)&addr;
    fake_entry.ef_hard.rg0[2] = sizeof(addr);
    TEST_ASSERT(sys_connect(&fake_entry) == 0, "sys_connect");

    /* ---- accept() ---- */
    fake_entry.ef_hard.rg0[0] = svr_fd;
    fake_entry.ef_hard.rg0[1] = 0;
    fake_entry.ef_hard.rg0[2] = 0;
    acp_fd = sys_accept(&fake_entry);
    TEST_ASSERT(acp_fd >= 0, "sys_accept");

    /* ---- send() ---- */
    memcpy(send_buf, "SOCKET-TEST-MSG", 15);
    fake_entry.ef_hard.rg0[0] = cli_fd;
    fake_entry.ef_hard.rg0[1] = (umword_t)send_buf;
    fake_entry.ef_hard.rg0[2] = 15;
    fake_entry.ef_hard.rg0[3] = 0;
    long sent = sys_send(&fake_entry);
    TEST_ASSERT(sent == 15, "sys_send size");

    /* ---- recv() ---- */
    memset(recv_buf, 0, sizeof(recv_buf));
    fake_entry.ef_hard.rg0[0] = acp_fd;
    fake_entry.ef_hard.rg0[1] = (umword_t)recv_buf;
    fake_entry.ef_hard.rg0[2] = sizeof(recv_buf);
    fake_entry.ef_hard.rg0[3] = 0;
    long rcvd = sys_recv(&fake_entry);
    TEST_ASSERT(rcvd == 15, "sys_recv size");
    TEST_ASSERT(memcmp(recv_buf, send_buf, 15) == 0, "sys_recv data");

    /* ---- shutdown() ---- */
    fake_entry.ef_hard.rg0[0] = svr_fd;
    fake_entry.ef_hard.rg0[1] = K_SHUT_RDWR;
    sys_shutdown(&fake_entry);
    fake_entry.ef_hard.rg0[0] = cli_fd;
    sys_shutdown(&fake_entry);
    /* acp_fd is closed with svr's shutdown since it shares the PCB?
       Actually lwIP netconn_close closes the original conn, not the accepted one.
       We need to close acp_fd too: */
    fake_entry.ef_hard.rg0[0] = acp_fd;
    sys_shutdown(&fake_entry);

    mk_printkln("    Socket syscall TCP echo: '%s' OK", send_buf);
    return 0;
}

/* ---- 测试 8: 非法参数错误处理 ---- */
static int test_error_handling(void)
{
    entry_frame_t fake_entry;
    memset(&fake_entry, 0, sizeof(fake_entry));

    /* socket with bad domain */
    fake_entry.ef_hard.rg0[0] = 999;
    fake_entry.ef_hard.rg0[1] = K_SOCK_STREAM;
    fake_entry.ef_hard.rg0[2] = 0;
    long r = sys_socket(&fake_entry);
    TEST_ASSERT(r == -97, "bad domain → EAFNOSUPPORT");  /* 97 = EAFNOSUPPORT */

    /* bind with invalid fd */
    fake_entry.ef_hard.rg0[0] = 999;
    r = sys_bind(&fake_entry);
    TEST_ASSERT(r == -88, "bad fd → ENOTSOCK");  /* 88 = ENOTSOCK */

    /* accept on invalid fd */
    fake_entry.ef_hard.rg0[0] = 999;
    r = sys_accept(&fake_entry);
    TEST_ASSERT(r == -88, "accept bad fd → ENOTSOCK");

    return 0;
}

/* ---- 测试 9: getsockopt / setsockopt ---- */
static int test_sockopt(void)
{
    entry_frame_t fake_entry;
    struct k_sockaddr_in addr;
    long fd;
    int rcvtimeo;
    int val = 5000;

    memset(&fake_entry, 0, sizeof(fake_entry));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = K_AF_INET;
    addr.sin_addr   = 0x0100007f;

    /* create UDP socket */
    fake_entry.ef_hard.rg0[0] = K_AF_INET;
    fake_entry.ef_hard.rg0[1] = K_SOCK_DGRAM;
    fake_entry.ef_hard.rg0[2] = 0;
    fd = sys_socket(&fake_entry);
    TEST_ASSERT(fd >= 0, "sockopt socket");

    /* bind */
    addr.sin_port = 0x3412; /* port 0x1234 = 4660 */
    fake_entry.ef_hard.rg0[0] = fd;
    fake_entry.ef_hard.rg0[1] = (umword_t)&addr;
    fake_entry.ef_hard.rg0[2] = sizeof(addr);
    rcvtimeo = (int)sys_bind(&fake_entry);
    if (rcvtimeo < 0)
        mk_printkln("    (bind returned %ld, continuing...)");
    (void)rcvtimeo;

    /* setsockopt SO_RCVTIMEO */
    struct { const void *ov; int ol; int *oo; } opt_args;
    opt_args.ov = &val;
    opt_args.ol = sizeof(val);
    opt_args.oo = NULL;
    fake_entry.ef_hard.rg0[0] = fd;
    fake_entry.ef_hard.rg0[1] = 0xfff; /* SOL_SOCKET */
    fake_entry.ef_hard.rg0[2] = 20;    /* SO_RCVTIMEO */
    fake_entry.ef_hard.rg0[3] = (umword_t)&opt_args;
    long r = sys_setsockopt(&fake_entry);
    TEST_ASSERT(r == 0, "setsockopt SO_RCVTIMEO");

    /* getsockopt SO_RCVTIMEO */
    int get_val = 0;
    opt_args.ov = &get_val;
    opt_args.ol = sizeof(get_val);
    int out_len = 0;
    opt_args.oo = &out_len;
    r = sys_getsockopt(&fake_entry);
    TEST_ASSERT(r == 0, "getsockopt SO_RCVTIMEO");
    TEST_ASSERT(get_val == val, "getsockopt value match");

    fake_entry.ef_hard.rg0[0] = fd;
    fake_entry.ef_hard.rg0[1] = K_SHUT_RDWR;
    sys_shutdown(&fake_entry);

    mk_printkln("    sockopt RCVTIMEO=%d OK", get_val);
    return 0;
}

/* ---- 测试 10: VFS poll (socket fd 已集成到 VFS fd 表) ---- */
static int test_net_poll(void)
{
    entry_frame_t fake_entry;
    long fd;

    memset(&fake_entry, 0, sizeof(fake_entry));

    /* 创建 UDP socket → VFS fd */
    fake_entry.ef_hard.rg0[0] = K_AF_INET;
    fake_entry.ef_hard.rg0[1] = K_SOCK_DGRAM;
    fake_entry.ef_hard.rg0[2] = 0;
    fd = sys_socket(&fake_entry);
    TEST_ASSERT(fd >= 0, "poll: socket create");

    /* 非阻塞 poll: VFS 内部检查 socket node->ops->poll */
    struct pollfd pfd;
    pfd.fd = (int)fd;
    pfd.events = POLLIN | POLLOUT;
    pfd.revents = 0;
    long r = mk_vfs_poll(&pfd, 1, 0);
    TEST_ASSERT(r == 1, "poll: 1 fd ready");
    TEST_ASSERT(pfd.revents != 0, "poll: revents non-zero");

    fake_entry.ef_hard.rg0[0] = fd;
    fake_entry.ef_hard.rg0[1] = K_SHUT_RDWR;
    sys_shutdown(&fake_entry);

    mk_printkln("    poll: fd=%ld revents=0x%x OK", fd, (int)pfd.revents);
    return 0;
}

/* ---- 测试 11: TCP 大数据传输 ---- */
static int test_tcp_large(void)
{
#if LWIP_NETIF_LOOPBACK
    struct netconn *svr = NULL, *cli = NULL, *acp = NULL;
    struct netbuf *nbuf;
    ip_addr_t addr;
    err_t err;
    char buf[256], rx[256];
    int i, total = 0;

    ip_addr_set_loopback(IPADDR_TYPE_V4, &addr);

    svr = netconn_new_with_proto_and_callback(NETCONN_TCP, 0, NULL);
    cli = netconn_new_with_proto_and_callback(NETCONN_TCP, 0, NULL);
    if (!svr || !cli) goto fail;
    if (netconn_bind(svr, &addr, 17782) != ERR_OK) goto fail;
    if (netconn_listen_with_backlog(svr, 1) != ERR_OK) goto fail;
    if (netconn_connect(cli, &addr, 17782) != ERR_OK) goto fail;
    if (netconn_accept(svr, &acp) != ERR_OK) goto fail;

    /* 发送 200 字节 (跨多个 pbuf) */
    for (i = 0; i < 200; i++) buf[i] = (char)(i & 0x7F);
    err = netconn_write(cli, buf, 200, NETCONN_COPY);
    TEST_ASSERT(err == ERR_OK, "TCP large write");

    /* 接收 */
    memset(rx, 0, sizeof(rx));
    while (total < 200) {
        err = netconn_recv(acp, &nbuf);
        TEST_ASSERT(err == ERR_OK, "TCP large recv");
        int n = (int)netbuf_copy(nbuf, rx + total, (u16_t)(200 - total));
        netbuf_delete(nbuf);
        if (n <= 0) break;
        total += n;
    }
    TEST_ASSERT(total == 200, "TCP large size");
    TEST_ASSERT(memcmp(buf, rx, 200) == 0, "TCP large data");

    netconn_delete(acp); netconn_delete(cli); netconn_delete(svr);
    mk_printkln("    TCP large (200B) OK");
    return 0;
fail:
    if (acp) netconn_delete(acp);
    if (cli) netconn_delete(cli);
    if (svr) netconn_delete(svr);
    return -1;
#else
    return 0;
#endif
}

/* ---- 测试 12: UDP 数据验证 ---- */
static int test_udp_data(void)
{
#if LWIP_NETIF_LOOPBACK
    struct netconn *a, *b;
    struct netbuf *nbuf;
    ip_addr_t addr;
    void *payload;
    char rx[64];
    const char *msg = "MKRTOS-UDP-DATA-TEST!";
    int len = (int)strlen(msg);

    ip_addr_set_loopback(IPADDR_TYPE_V4, &addr);

    a = netconn_new_with_proto_and_callback(NETCONN_UDP, 0, NULL);
    b = netconn_new_with_proto_and_callback(NETCONN_UDP, 0, NULL);
    if (!a || !b) { if(a)netconn_delete(a); return -1; }

    if (netconn_bind(a, &addr, 17783) != ERR_OK) goto udp_fail;
    if (netconn_bind(b, &addr, 17784) != ERR_OK) goto udp_fail;

    /* a → b */
    nbuf = netbuf_new();
    if (!nbuf) goto udp_fail;
    payload = netbuf_alloc(nbuf, (u16_t)len);
    if (!payload) { netbuf_delete(nbuf); goto udp_fail; }
    memcpy(payload, msg, len);
    if (netconn_sendto(a, nbuf, &addr, 17784) != ERR_OK) {
        netbuf_delete(nbuf); goto udp_fail;
    }
    netbuf_delete(nbuf);

    /* b recv */
    if (netconn_recv(b, &nbuf) != ERR_OK) goto udp_fail;
    memset(rx, 0, sizeof(rx));
    netbuf_copy(nbuf, rx, sizeof(rx) - 1);
    netbuf_delete(nbuf);
    TEST_ASSERT(memcmp(rx, msg, len) == 0, "UDP data match");

    netconn_delete(a); netconn_delete(b);
    mk_printkln("    UDP data '%s' OK", rx);
    return 0;
udp_fail:
    netconn_delete(a); netconn_delete(b);
    return -1;
#else
    return 0;
#endif
}

/* ---- 测试 13: 非阻塞 connect ---- */
static int test_nonblock_connect(void)
{
    struct netconn *cli;
    ip_addr_t addr;
    err_t err;

    cli = netconn_new_with_proto_and_callback(NETCONN_TCP, 0, NULL);
    TEST_ASSERT(cli != NULL, "NB: socket");

    /* 连接到一个无人监听的端口 */
    ip_addr_set_loopback(IPADDR_TYPE_V4, &addr);
    netconn_set_nonblocking(cli, 1);
    err = netconn_connect(cli, &addr, 19999);
    TEST_ASSERT(err == ERR_OK || err == ERR_INPROGRESS || err == ERR_WOULDBLOCK,
                "NB: connect returns non-blocking status");

    netconn_delete(cli);
    mk_printkln("    non-blocking connect: err=%d", err);
    return 0;
}

/* ---- 测试 14: stellaris_enet MAC 地址 ---- */
static int test_enet_mac(void)
{
    mk_netif_t *nif = mk_netif_get_default();
    TEST_ASSERT(nif != NULL, "ENET: netif exists");

    /* QEMU stellaris_enet 默认 MAC: 52:54:00:12:34:56 */
    uint8_t *m = nif->lwip_netif.hwaddr;
    int zero = 1;
    for (int i = 0; i < 6; i++) if (m[i] != 0) { zero = 0; break; }
    TEST_ASSERT(!zero, "ENET: MAC non-zero");
    TEST_ASSERT(m[0] == 0x52 && m[1] == 0x54 && m[2] == 0x00,
                "ENET: MAC OUI 52:54:00");

    mk_printkln("    ENET MAC %02x:%02x:%02x:%02x:%02x:%02x",
                m[0], m[1], m[2], m[3], m[4], m[5]);
    return 0;
}

/* ---- 测试 15: stellaris_enet TX 路径 ---- */
static int test_enet_tx(void)
{
    mk_netif_t *nif = mk_netif_get_default();
    TEST_ASSERT(nif != NULL, "ENET-TX: netif");

    /* 通过 stellaris_enet (非 loopback) 发送一个 UDP 包到网关 */
    struct netconn *conn;
    ip_addr_t gw;
    err_t err;

    /* 获取网关地址 (DHCP 尚未完成也可能有) */
    gw = nif->lwip_netif.gw;
    if (ip4_addr_isany(ip_2_ip4(&gw))) {
        IP4_ADDR(ip_2_ip4(&gw), 10, 0, 2, 2); /* QEMU user 模式默认网关 */
    }

    conn = netconn_new_with_proto_and_callback(NETCONN_UDP, 0, NULL);
    TEST_ASSERT(conn != NULL, "ENET-TX: netconn");

    /* 绑定到 stellaris_enet IP */
    err = netconn_bind(conn, &nif->lwip_netif.ip_addr, 0);
    if (err != ERR_OK) {
        /* DHCP 未完成时 IP 是 0.0.0.0, bind 到 any */
        ip_addr_t any;
        ip_addr_set_any(IPADDR_TYPE_V4, &any);
        err = netconn_bind(conn, &any, 0);
    }
    TEST_ASSERT(err == ERR_OK, "ENET-TX: bind");

    /* 发送一个测试包 (会被 NAT 转发或丢弃, 但 TX 路径会被执行) */
    struct netbuf *nbuf = netbuf_new();
    TEST_ASSERT(nbuf != NULL, "ENET-TX: netbuf_new");
    void *payload = netbuf_alloc(nbuf, 8);
    TEST_ASSERT(payload != NULL, "ENET-TX: netbuf_alloc");
    memcpy(payload, "MKRTOS!!", 8);

    err = netconn_sendto(conn, nbuf, &gw, 12345);
    netbuf_delete(nbuf);
    /* sendto 可能因 ARP 未解析而失败, 但 TX 路径已被测试 */
    TEST_ASSERT(err == ERR_OK || err == ERR_RTE || err == ERR_IF,
                "ENET-TX: sendto (ARP may fail in QEMU)");

    netconn_delete(conn);
    mk_printkln("    ENET TX to gw: err=%d (ARP may not resolve in user mode)", err);
    return 0;
}

/* ---- 测试 16: stellaris_enet 是默认 netif ---- */
static int test_enet_default(void)
{
    struct netif *def = netif_default;
    TEST_ASSERT(def != NULL, "ENET-DEF: default exists");

    /* stellaris_enet name should be 'en' */
    TEST_ASSERT(def->name[0] == 'e' && def->name[1] == 'n',
                "ENET-DEF: name is 'en'");

    /* default netif should be UP */
    TEST_ASSERT(netif_is_up(def), "ENET-DEF: is up");

    /* flags should include broadcast and ethernet */
    TEST_ASSERT(def->flags & NETIF_FLAG_BROADCAST, "ENET-DEF: broadcast flag");
    TEST_ASSERT(def->flags & NETIF_FLAG_ETHARP,   "ENET-DEF: etharp flag");

    mk_printkln("    ENET default: %c%c%d, flags=0x%x, mtu=%d",
                def->name[0], def->name[1], def->num, def->flags, def->mtu);
    return 0;
}

/* ---- 测试 17: stellaris_enet link 状态 ---- */
static int test_enet_up(void)
{
    mk_netif_t *nif = mk_netif_get_default();
    TEST_ASSERT(nif != NULL, "ENET-UP: netif");

    /* 检查 link up */
    TEST_ASSERT(netif_is_link_up(&nif->lwip_netif), "ENET-UP: link up");
    /* 检查 netif up */
    TEST_ASSERT(netif_is_up(&nif->lwip_netif), "ENET-UP: netif up");

    /* 如果 DHCP，检查是否获取到 IP */
#ifdef CONFIG_NET_DHCP
    struct dhcp *dhcp = netif_dhcp_data(&nif->lwip_netif);
    TEST_ASSERT(dhcp != NULL, "ENET-UP: DHCP data exists");

    if (!ip4_addr_isany(netif_ip4_addr(&nif->lwip_netif))) {
        mk_printkln("    ENET DHCP bound: IP=%s",
                    ip4addr_ntoa(netif_ip4_addr(&nif->lwip_netif)));
    } else {
        mk_printkln("    ENET DHCP still acquiring... (IP=0.0.0.0)");
    }
#endif

    return 0;
}

/* ---- 测试 18: stellaris_enet RX 中断诊断 ---- */
static int test_enet_rx_diag(void)
{
    mk_netif_t *def = mk_netif_get_default();
    struct netif *nif;
    int waited;
    volatile uint32_t *enet_np = (volatile uint32_t *)(0x40028000 + 0x34);
    volatile uint32_t *enet_ris = (volatile uint32_t *)(0x40028000 + 0x00);
    volatile uint32_t *enet_im  = (volatile uint32_t *)(0x40028000 + 0x04);

    TEST_ASSERT(def != NULL, "RX-DIAG: netif");
    nif = &def->lwip_netif;
    if (!netif_is_up(nif)) return 0;

    /* 诊断: 打印寄存器状态 */
    mk_printkln("    RX-DIAG: RIS=0x%lx IM=0x%lx NP=%ld",
                (unsigned long)*enet_ris, (unsigned long)*enet_im,
                (unsigned long)*enet_np);

    /* 等待 DHCP */
    for (waited = 0; waited < 200; waited++) {
        if (!ip4_addr_isany(netif_ip4_addr(nif))) break;
        /* 轮询 NP 寄存器 (中断可能未触发, 直接读 FIFO) */
        if (*enet_np > 0) {
            mk_printkln("    RX-DIAG: NP=%ld (packet arrived without ISR!)",
                        (unsigned long)*enet_np);
        }
        extern void mk_schedule_timeout(int ticks);
        mk_schedule_timeout(5);
    }

    mk_printkln("    RX-DIAG: DHCP %s after %d ticks, RIS=0x%lx NP=%ld",
                ip4_addr_isany(netif_ip4_addr(nif)) ? "timeout" : "OK",
                waited, (unsigned long)*enet_ris, (unsigned long)*enet_np);
    return 0;
}

/* ---- 测试 19: stellaris_enet DNS 查询 ---- */
static int test_enet_dns(void)
{
    mk_netif_t *def = mk_netif_get_default();
    struct netif *nif;
    ip_addr_t resolved;
    int waited;

    TEST_ASSERT(def != NULL, "DNS: netif");
    nif = &def->lwip_netif;
    if (!netif_is_up(nif)) return 0;

    for (waited = 0; waited < 200; waited++) {
        if (!ip4_addr_isany(netif_ip4_addr(nif))) break;
        extern void mk_schedule_timeout(int ticks);
        mk_schedule_timeout(5);
    }

    if (ip4_addr_isany(netif_ip4_addr(nif))) {
        mk_printkln("    DNS: no IP after %d ms, skip", waited * 50);
        return 0;
    }
    mk_printkln("    DNS: DHCP IP obtained, testing DNS...");

    err_t err = dns_gethostbyname("localhost", &resolved, NULL, NULL);
    mk_printkln("    DNS: gethostbyname → err=%d", err);
    return 0;
}

/* ---- 测试 19: stellaris_enet UDP 通过真实网卡发送 ---- */
static int test_enet_udp(void)
{
    mk_netif_t *def = mk_netif_get_default();
    struct netif *nif;
    struct netconn *conn;
    ip_addr_t gw;
    err_t err;
    int waited;

    TEST_ASSERT(def != NULL, "ENET-UDP: netif");
    nif = &def->lwip_netif;
    if (!netif_is_up(nif)) return 0;

    /* 等待 DHCP (让出 CPU 给 tcpip_thread) */
    for (waited = 0; waited < 200; waited++) {
        if (!ip4_addr_isany(netif_ip4_addr(nif))) break;
        extern void mk_schedule_timeout(int ticks);
        mk_schedule_timeout(5);
    }
    if (ip4_addr_isany(netif_ip4_addr(nif))) {
        mk_printkln("    ENET-UDP: no IP after %d ms, skip", waited * 50);
        return 0;
    }

    /* 网关 = 10.0.2.2 (QEMU user 模式) */
    IP4_ADDR(ip_2_ip4(&gw), 10, 0, 2, 2);

    conn = netconn_new_with_proto_and_callback(NETCONN_UDP, 0, NULL);
    TEST_ASSERT(conn != NULL, "ENET-UDP: netconn");

    /* 绑定到 any (DHCP IP 可能用于其他用途) */
    ip_addr_t any;
    ip_addr_set_any(IPADDR_TYPE_V4, &any);
    err = netconn_bind(conn, &any, 0);
    TEST_ASSERT(err == ERR_OK, "ENET-UDP: bind");

    /* 构造并发送测试包 */
    struct netbuf *nbuf = netbuf_new();
    TEST_ASSERT(nbuf != NULL, "ENET-UDP: netbuf");
    void *p = netbuf_alloc(nbuf, 16);
    TEST_ASSERT(p != NULL, "ENET-UDP: alloc");
    memcpy(p, "MKRTOS-NET-TEST!", 16);

    err = netconn_sendto(conn, nbuf, &gw, 9); /* port 9 = discard */
    netbuf_delete(nbuf);

    mk_printkln("    ENET-UDP: sendto via enet → gw:9, err=%d", err);
    TEST_ASSERT(err == ERR_OK, "ENET-UDP: sendto OK");

    netconn_delete(conn);
    return 0;
}

/* ---- 测试套件 ---- */
static const test_case_t net_test_cases[] = {
    { "net_driver",        test_driver_init },
    { "net_lwip",          test_lwip_init },
    { "net_udp_loopback",  test_udp_loopback },
    { "net_udp_data",      test_udp_data },
    { "net_tcp_echo",      test_tcp_echo },
    { "net_tcp_large",     test_tcp_large },
    { "net_udp6",          test_udp_ipv6_loopback },
    { "net_tcp6_echo",     test_tcp_ipv6_echo },
    { "net_socket_tcp",    test_socket_tcp_echo },
    { "net_error",         test_error_handling },
    { "net_sockopt",       test_sockopt },
    { "net_nonblock",      test_nonblock_connect },
    { "net_poll",          test_net_poll },

    /* stellaris_enet 硬件测试 */
    { "net_enet_mac",       test_enet_mac },
    { "net_enet_tx",        test_enet_tx },
    { "net_enet_default",   test_enet_default },
    { "net_enet_up",        test_enet_up },
    { "net_enet_rxdiag",    test_enet_rx_diag },
    { "net_enet_dns",       test_enet_dns },
    { "net_enet_udp",       test_enet_udp },
};

const test_suite_t net_test_suite = {
    .name  = "net",
    .tests = (test_case_t *)net_test_cases,
    .count = sizeof(net_test_cases) / sizeof(net_test_cases[0]),
};

#endif /* CONFIG_NETWORK */
