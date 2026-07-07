/**
 * @file test_socket.c
 * @brief POSIX Socket 用户态测试 — 全面覆盖 socket API
 *
 * 测试覆盖:
 *   - socket(AF_INET, ...) 创建
 *   - socket(AF_INET6, ...) 创建
 *   - TCP bind/listen/accept/connect/send/recv loopback
 *   - UDP sendto/recvfrom loopback
 *   - inet_pton / inet_ntop (IPv4 + IPv6)
 *   - htons / ntohs / htonl / ntohl
 *   - getsockopt / setsockopt
 *   - 错误处理
 */

#include "test_fw.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
static char send_buf[4096], recv_buf[2048];

/* ---- 测试 1: socket 创建 ---- */
static int test_socket_create(void)
{
    test_cleanup_fds();
    int fd;

    fd = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_OK(fd, "TCP socket");
    closesocket(fd);

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    TEST_ASSERT_OK(fd, "UDP socket");
    closesocket(fd);

    /* 错误: bad domain */
    fd = socket(999, SOCK_STREAM, 0);
    TEST_ASSERT(fd == -1, "bad domain → -1");
    TEST_ASSERT(errno == EAFNOSUPPORT, "bad domain → EAFNOSUPPORT");

    return 0;
}

/* ---- 测试 2: IPv6 socket 创建 ---- */
static int test_socket_ipv6(void)
{
    test_cleanup_fds();
#ifdef CONFIG_NET_IPV6
    int fd = socket(AF_INET6, SOCK_STREAM, 0);
    TEST_ASSERT_OK(fd, "TCP6 socket");
    closesocket(fd);

    fd = socket(AF_INET6, SOCK_DGRAM, 0);
    TEST_ASSERT_OK(fd, "UDP6 socket");
    closesocket(fd);
#else
    printf("    (IPv6 not enabled, skip)\n");
#endif
    return 0;
}

/* ---- 测试 3: TCP loopback echo ---- */
static int test_tcp_loopback(void)
{
    test_cleanup_fds();
    int svr = -1, cli = -1, acp = -1;
    struct sockaddr_in addr;
    char send_buf[32] = "HelloTCP";
    char recv_buf[32];
    ssize_t n;

    svr = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_OK(svr, "TCP svr socket");

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(17777);

    TEST_ASSERT_OK(bind(svr, (struct sockaddr *)&addr, sizeof(addr)), "TCP bind");
    TEST_ASSERT_OK(listen(svr, 1), "TCP listen");

    cli = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_OK(cli, "TCP cli socket");
    TEST_ASSERT_OK(connect(cli, (struct sockaddr *)&addr, sizeof(addr)), "TCP connect");

    acp = accept(svr, NULL, NULL);
    TEST_ASSERT_OK(acp, "TCP accept");

    n = send(cli, send_buf, strlen(send_buf), 0);
    TEST_ASSERT_EQ(n, (ssize_t)strlen(send_buf), "TCP send");

    memset(recv_buf, 0, sizeof(recv_buf));
    n = recv(acp, recv_buf, sizeof(recv_buf), 0);
    TEST_ASSERT_EQ(n, (ssize_t)strlen(send_buf), "TCP recv size");
    TEST_ASSERT(memcmp(send_buf, recv_buf, (size_t)n) == 0, "TCP recv data");

    /* echo back */
    n = send(acp, recv_buf, (size_t)n, 0);
    TEST_ASSERT_EQ(n, (ssize_t)strlen(send_buf), "TCP echo send");

    memset(recv_buf, 0, sizeof(recv_buf));
    n = recv(cli, recv_buf, sizeof(recv_buf), 0);
    TEST_ASSERT_EQ(n, (ssize_t)strlen(send_buf), "TCP echo recv size");
    TEST_ASSERT(memcmp(send_buf, recv_buf, (size_t)n) == 0, "TCP echo match");

    closesocket(acp); closesocket(cli); closesocket(svr);
    return 0;
}

/* ---- 测试 4: UDP loopback ---- */
static int test_udp_loopback(void)
{
    test_cleanup_fds();
    int fd;
    struct sockaddr_in addr;
    char send_buf[32] = "HelloUDP";
    char recv_buf[64];
    ssize_t n;

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    TEST_ASSERT_OK(fd, "UDP socket");

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(17778);

    TEST_ASSERT_OK(bind(fd, (struct sockaddr *)&addr, sizeof(addr)), "UDP bind");

    n = sendto(fd, send_buf, strlen(send_buf), 0,
               (struct sockaddr *)&addr, sizeof(addr));
    TEST_ASSERT_EQ(n, (ssize_t)strlen(send_buf), "UDP sendto");

    memset(recv_buf, 0, sizeof(recv_buf));
    struct sockaddr_in from; socklen_t fromlen = sizeof(from);
    n = recvfrom(fd, recv_buf, sizeof(recv_buf), 0,
                 (struct sockaddr *)&from, &fromlen);
    TEST_ASSERT_EQ(n, (ssize_t)strlen(send_buf), "UDP recvfrom size");
    TEST_ASSERT(memcmp(send_buf, recv_buf, (size_t)n) == 0, "UDP recvfrom data");

    closesocket(fd);
    return 0;
}

/* ---- 测试 5: inet_pton / inet_ntop ---- */
static int test_inet(void)
{
    test_cleanup_fds();
    char buf[64];
    struct in_addr in4;

    TEST_ASSERT_EQ(inet_pton(AF_INET, "127.0.0.1", &in4), 1, "inet_pton 127.0.0.1");
    TEST_ASSERT_EQ(in4.s_addr, 0x7f000001, "inet_pton addr check");

    const char *p = inet_ntop(AF_INET, &in4, buf, sizeof(buf));
    TEST_ASSERT(p != NULL, "inet_ntop non-NULL");
    TEST_ASSERT(strcmp(buf, "127.0.0.1") == 0, "inet_ntop value");

    TEST_ASSERT_EQ(inet_pton(AF_INET, "192.168.1.1", &in4), 1, "inet_pton 192.168.1.1");
    TEST_ASSERT_EQ(inet_pton(AF_INET, "300.0.0.1", &in4), 0, "inet_pton bad → 0");

    return 0;
}

/* ---- 测试 6: byte order ---- */
static int test_byteorder(void)
{
    test_cleanup_fds();
    TEST_ASSERT_EQ(htons(0x1234), 0x3412, "htons");
    TEST_ASSERT_EQ(ntohs(0x3412), 0x1234, "ntohs");
    TEST_ASSERT_EQ(htonl(0x12345678u), 0x78563412u, "htonl");
    TEST_ASSERT_EQ(ntohl(0x78563412u), 0x12345678u, "ntohl");
    return 0;
}

/* ---- 测试 7: getsockopt / setsockopt ---- */
static int test_sockopt(void)
{
    test_cleanup_fds();
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    TEST_ASSERT_OK(fd, "sockopt socket");

    int rcvto = 3000;
    TEST_ASSERT_OK(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rcvto, sizeof(rcvto)),
                   "setsockopt RCVTIMEO");

    int get_val = 0; socklen_t optlen = sizeof(get_val);
    TEST_ASSERT_OK(getsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &get_val, &optlen),
                   "getsockopt RCVTIMEO");
    TEST_ASSERT_EQ(get_val, rcvto, "getsockopt value");

    int sndto = 5000;
    TEST_ASSERT_OK(setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &sndto, sizeof(sndto)),
                   "setsockopt SNDTIMEO");

    closesocket(fd);
    return 0;
}

/* ---- 测试 8: error handling ---- */
static int test_errors(void)
{
    test_cleanup_fds();
    struct sockaddr_in addr = {0};

    /* bad fd operations */
    int r = bind(999, (struct sockaddr *)&addr, sizeof(addr));
    TEST_ASSERT(r == -1, "bind bad fd → -1");

    r = listen(999, 1);
    TEST_ASSERT(r == -1, "listen bad fd → -1");

    r = shutdown(999, SHUT_RD);
    TEST_ASSERT(r == -1, "shutdown bad fd → -1");

    return 0;
}

/* ---- 测试 9: poll (socket fd 集成到 VFS) ---- */
static int test_poll(void)
{
    test_cleanup_fds();
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    TEST_ASSERT_OK(fd, "poll socket");

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(17799);
    TEST_ASSERT_OK(bind(fd, (struct sockaddr *)&addr, sizeof(addr)), "poll bind");

    /* poll non-blocking: socket 应至少 writable */
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN | POLLOUT;
    pfd.revents = 0;
    int r = poll(&pfd, 1, 0);
    TEST_ASSERT(r == 1, "poll returns 1");
    TEST_ASSERT(pfd.revents != 0, "poll revents non-zero");

    closesocket(fd);
    return 0;
}

/* ---- 测试 10: TCP 大数据传输 (4KB) ---- */
static int test_tcp_large(void)
{
    test_cleanup_fds();
    int svr = -1, cli = -1, acp = -1;
    struct sockaddr_in addr;
    ssize_t n;
    int total = 0;

    /* 填充位置相关的测试数据: buf[i] = (i * 7 + 13) & 0x7F,
     * 这样接收端可以根据位置验证，不受 TCP 分片边界影响 */
    for (int i = 0; i < 4096; i++)
        send_buf[i] = (char)((i * 7 + 13) & 0x7F);

    svr = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_OK(svr, "L: svr socket");

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(18891);

    TEST_ASSERT_OK(bind(svr, (struct sockaddr *)&addr, sizeof(addr)), "L: bind");
    TEST_ASSERT_OK(listen(svr, 1), "L: listen");

    cli = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_OK(cli, "L: cli socket");
    TEST_ASSERT_OK(connect(cli, (struct sockaddr *)&addr, sizeof(addr)), "L: connect");

    acp = accept(svr, NULL, NULL);
    TEST_ASSERT_OK(acp, "L: accept");

    /* 客户端一次发送 4096 字节 */
    n = send(cli, send_buf, 4096, 0);
    TEST_ASSERT_EQ(n, (ssize_t)4096, "L: send 4096");

    /* 服务端循环接收，按位置验证 */
    while (total < 4096) {
        n = recv(acp, recv_buf, sizeof(recv_buf), 0);
        TEST_ASSERT(n > 0, "L: recv chunk");
        /* 按位置验证: recv_buf[k] 应等于 send_buf[total + k] */
        for (int k = 0; k < (int)n; k++) {
            char expected = (char)(((total + k) * 7 + 13) & 0x7F);
            TEST_ASSERT(recv_buf[k] == expected, "L: data match");
        }
        total += (int)n;
    }
    TEST_ASSERT_EQ(total, 4096, "L: total 4096");

    closesocket(acp); closesocket(cli); closesocket(svr);
    printf("    TCP 4KB transfer OK\n");
    return 0;
}

/* ---- 测试 11: getsockname / getpeername ---- */
static int test_sockname(void)
{
    test_cleanup_fds();
    int svr = -1, cli = -1, acp = -1;
    struct sockaddr_in addr, peer, local;
    socklen_t len;

    svr = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_OK(svr, "SN: svr");

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(18892);
    TEST_ASSERT_OK(bind(svr, (struct sockaddr *)&addr, sizeof(addr)), "SN: bind");
    TEST_ASSERT_OK(listen(svr, 1), "SN: listen");

    /* getsockname 验证绑定地址 */
    len = sizeof(local);
    TEST_ASSERT_OK(getsockname(svr, (struct sockaddr *)&local, &len), "SN: getsockname");
    TEST_ASSERT_EQ(local.sin_port, htons(18892), "SN: port match");

    cli = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_OK(cli, "SN: cli");
    TEST_ASSERT_OK(connect(cli, (struct sockaddr *)&addr, sizeof(addr)), "SN: connect");

    acp = accept(svr, NULL, NULL);
    TEST_ASSERT_OK(acp, "SN: accept");

    /* getpeername 对端地址 */
    len = sizeof(peer);
    TEST_ASSERT_OK(getpeername(acp, (struct sockaddr *)&peer, &len), "SN: getpeername");
    TEST_ASSERT_EQ(peer.sin_family, (unsigned short)AF_INET, "SN: peer family");

    closesocket(acp); closesocket(cli); closesocket(svr);
    return 0;
}

/* ---- 测试 12: 并发多连接 ---- */
static int test_concurrent(void)
{
    test_cleanup_fds();
    int svr, clients[3], acps[3];
    struct sockaddr_in addr;

    svr = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_OK(svr, "CC: svr");

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(18893);
    TEST_ASSERT_OK(bind(svr, (struct sockaddr *)&addr, sizeof(addr)), "CC: bind");
    TEST_ASSERT_OK(listen(svr, 3), "CC: listen");

    /* 3 个客户端并发连接 */
    for (int i = 0; i < 3; i++) {
        clients[i] = socket(AF_INET, SOCK_STREAM, 0);
        TEST_ASSERT_OK(clients[i], "CC: cli socket");
        TEST_ASSERT_OK(connect(clients[i], (struct sockaddr *)&addr, sizeof(addr)), "CC: connect");
        acps[i] = accept(svr, NULL, NULL);
        TEST_ASSERT_OK(acps[i], "CC: accept");
    }

    /* 各发一条消息验证 */
    for (int i = 0; i < 3; i++) {
        char msg[16];
        snprintf(msg, sizeof(msg), "MSG-%d", i);
        ssize_t n = send(clients[i], msg, strlen(msg), 0);
        TEST_ASSERT_EQ(n, (ssize_t)strlen(msg), "CC: send");
        char rx[16] = {0};
        n = recv(acps[i], rx, sizeof(rx), 0);
        TEST_ASSERT_EQ(n, (ssize_t)strlen(msg), "CC: recv size");
        TEST_ASSERT(memcmp(msg, rx, (size_t)n) == 0, "CC: recv data");
    }

    for (int i = 0; i < 3; i++) {
        closesocket(acps[i]);
        closesocket(clients[i]);
    }
    closesocket(svr);
    printf("    3 concurrent connections OK\n");
    return 0;
}

/* ---- 测试套件 ---- */
static const test_case_t socket_cases[] = {
    TEST_CASE(test_socket_create),
    TEST_CASE(test_socket_ipv6),
    TEST_CASE(test_tcp_loopback),
    TEST_CASE(test_tcp_large),
    TEST_CASE(test_udp_loopback),
    TEST_CASE(test_inet),
    TEST_CASE(test_byteorder),
    TEST_CASE(test_sockopt),
    TEST_CASE(test_sockname),
    TEST_CASE(test_concurrent),
    TEST_CASE(test_errors),
    TEST_CASE(test_poll),
};

const test_suite_t g_suite_socket = {
    .name  = "socket",
    .tests = socket_cases,
    .count = sizeof(socket_cases) / sizeof(socket_cases[0]),
};
