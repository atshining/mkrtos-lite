/**
 * @file inet.h
 * @brief Internet 地址转换 — POSIX arpa/inet.h
 */

#pragma once

#include <sys/socket.h>
#include <netinet/in.h>
#include <stdint.h>

/* ---- 前向声明 ---- */
int inet_pton(int af, const char *src, void *dst);
const char *inet_ntop(int af, const void *src, char *dst, socklen_t size);

/* ---- 字节序转换 (Cortex-M3 小端) ---- */

static inline uint16_t htons(uint16_t hostshort)
{
    return (uint16_t)((hostshort >> 8) | (hostshort << 8));
}

static inline uint32_t htonl(uint32_t hostlong)
{
    return ((hostlong & 0x000000FF) << 24) |
           ((hostlong & 0x0000FF00) << 8)  |
           ((hostlong & 0x00FF0000) >> 8)  |
           ((hostlong & 0xFF000000) >> 24);
}

#define ntohs(x) htons(x)
#define ntohl(x) htonl(x)

/* ---- IPv6 常量 ---- */
extern const struct in6_addr in6addr_any;
extern const struct in6_addr in6addr_loopback;

#define IN6ADDR_ANY_INIT    {{{0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}}}
#define IN6ADDR_LOOPBACK_INIT {{{0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1}}}

/* ---- 地址转换 ---- */

/**
 * @brief 将点分十进制字符串转换为网络字节序 uint32_t (仅 IPv4)
 */
static inline in_addr_t inet_addr(const char *cp)
{
    struct in_addr addr;
    if (inet_pton(AF_INET, cp, &addr) == 1) {
        return addr.s_addr;
    }
    return INADDR_NONE;
}

/**
 * @brief 兼容 inet_aton
 */
static inline int inet_aton(const char *cp, struct in_addr *inp)
{
    return inet_pton(AF_INET, cp, inp);
}

/**
 * @brief 将网络地址转换为点分十进制字符串
 */
const char *inet_ntop(int af, const void *src, char *dst, socklen_t size);

/**
 * @brief 将点分十进制字符串转换为网络地址
 */
int inet_pton(int af, const char *src, void *dst);

/**
 * @brief 兼容 inet_ntoa
 */
static inline char *inet_ntoa(struct in_addr in)
{
    static char buf[16];
    inet_ntop(AF_INET, &in, buf, sizeof(buf));
    return buf;
}
