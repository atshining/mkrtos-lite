/**
 * @file in.h
 * @brief Internet 地址定义 — POSIX netinet/in.h
 */

#pragma once

#include <sys/socket.h>
#include <stdint.h>

/* ---- 协议常量 ---- */
#undef IPPROTO_IP
#define IPPROTO_IP      0
#define IPPROTO_ICMP    1
#define IPPROTO_TCP     6
#define IPPROTO_UDP     17
#define IPPROTO_IPV6    41
#define IPPROTO_ICMPV6  58

/* ---- 知名端口 ---- */
#define IPPORT_ECHO     7
#define IPPORT_DISCARD  9
#define IPPORT_DAYTIME  13
#define IPPORT_HTTP     80
#define IPPORT_HTTPS    443

/* ---- 特殊地址 (主机字节序 → 网络字节序使用 htonl) ---- */
#define INADDR_ANY       ((in_addr_t)0x00000000)
#define INADDR_BROADCAST ((in_addr_t)0xffffffff)
#define INADDR_LOOPBACK  ((in_addr_t)0x7f000001)   /* 127.0.0.1 */

#define INADDR_NONE      ((in_addr_t)0xffffffff)

/* ---- 类型 ---- */
typedef uint32_t in_addr_t;
typedef uint16_t in_port_t;

/* ---- sockaddr_in 构造函数 ---- */
#define SIN_ZERO_LEN    8
