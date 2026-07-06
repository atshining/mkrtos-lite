/**
 * @file lwipopts.h
 * @brief lwIP options — MKRTOS-Lite (参考 contrib/ports/unix/posixlib/lwipopts.h)
 */

#pragma once

/* ---- OS ---- */
#define NO_SYS                  0
#define LWIP_SOCKET             0   /* 自实现 socket */
#define LWIP_NETCONN            1
#define LWIP_NETIF_API          1

/* ---- 协议栈 ---- */
#define LWIP_IPV4               1
#define LWIP_ETHERNET           1
#ifdef CONFIG_NET_IPV6
#define LWIP_IPV6               1
#else
#define LWIP_IPV6               0
#endif
#define LWIP_TCP                1
#define LWIP_UDP                1
#define LWIP_RAW                1
#define LWIP_ICMP               1
#define LWIP_IGMP               1
#ifdef CONFIG_NET_DHCP
#define LWIP_DHCP               1
#else
#define LWIP_DHCP               0
#endif
#define LWIP_DNS                1
#define LWIP_ARP                1
#define LWIP_AUTOIP             0
#define LWIP_SNMP               1

/* ---- 内存: heap-based pools (对齐 posixlib 参考) ---- */
#define MEM_ALIGNMENT           4
#define MEM_SIZE                CONFIG_NET_MEM_SIZE
// #define MEMP_MEM_MALLOC         1   /* 动态分配, 不用静态池 */
// #define MEM_USE_POOLS           0

#define MEMP_NUM_RAW_PCB        2
#define MEMP_NUM_UDP_PCB        CONFIG_NET_NUM_UDP_PCB
#define MEMP_NUM_TCP_PCB        CONFIG_NET_NUM_TCP_PCB
#define MEMP_NUM_TCP_PCB_LISTEN 4
#define MEMP_NUM_TCP_SEG        16
#define MEMP_NUM_NETBUF         8
#define MEMP_NUM_NETCONN        CONFIG_NET_NUM_SOCKETS
#define MEMP_NUM_TCPIP_MSG_API  8
#define MEMP_NUM_TCPIP_MSG_INPKT 8
#define MEMP_NUM_SYS_TIMEOUT    12

#define PBUF_POOL_SIZE          CONFIG_NET_PBUF_POOL_SIZE
#define PBUF_POOL_BUFSIZE       CONFIG_NET_PBUF_POOL_BUFSIZE

/* ---- 线程/核心锁 (对齐 posixlib) ---- */
#define LWIP_TCPIP_CORE_LOCKING         1
#define LWIP_TCPIP_CORE_LOCKING_INPUT   0
#define SYS_LIGHTWEIGHT_PROT            1

/* ---- 错误处理 (对齐 posixlib) ---- */
#define LWIP_NOASSERT_ON_ERROR      1
#define LWIP_DISABLE_TCP_SANITY_CHECKS  1

/* ---- TCP (对齐 posixlib) ---- */
#define TCP_MSS                 CONFIG_NET_TCP_MSS
#define TCP_SND_BUF             (4 * TCP_MSS)
#define TCP_WND                 (8 * TCP_MSS)
#define TCP_QUEUE_OOSEQ         1
#define TCP_TTL                 255
#define TCP_LISTEN_BACKLOG      1

/* ---- Socket 选项 ---- */
#define SO_REUSE                        1
#define LWIP_SO_RCVTIMEO                1
#define LWIP_SO_SNDTIMEO                1
#define LWIP_SO_RCVBUF                  1

/* ---- Netif ---- */
#define LWIP_NETIF_TX_SINGLE_PBUF       1
#ifdef CONFIG_NET_LOOPBACK
#define LWIP_NETIF_LOOPBACK             1
#define LWIP_HAVE_LOOPIF                1
#define LWIP_LOOPBACK_MAX_PBUFS         8
#else
#define LWIP_NETIF_LOOPBACK             0
#define LWIP_HAVE_LOOPIF                0
#endif
#define LWIP_NETIF_HOSTNAME             1
#define LWIP_NETIF_LINK_CALLBACK        1
#define LWIP_NETIF_STATUS_CALLBACK      1

/* ---- ARP ---- */
#define ARP_TABLE_SIZE          10
#define ARP_QUEUEING            1

/* ---- IP ---- */
#define IP_FORWARD              0
#define IP_REASSEMBLY           1
#define IP_FRAG                 0
#define ICMP_TTL                255
#define UDP_TTL                 255

/* ---- mbox sizes ---- */
#define TCPIP_MBOX_SIZE                 16
#define DEFAULT_RAW_RECVMBOX_SIZE       4
#define DEFAULT_UDP_RECVMBOX_SIZE       6
#define DEFAULT_TCP_RECVMBOX_SIZE       6
#define DEFAULT_ACCEPTMBOX_SIZE         4

#define TCPIP_THREAD_STACKSIZE (1024 * 3)
#define TCPIP_THREAD_PRIO 2

/* ---- IPv6 (对齐 posixlib) ---- */
#ifdef CONFIG_NET_IPV6
#define LWIP_IPV6                       1
#define LWIP_IPV6_DHCP6                 1
#define LWIP_IPV6_MLD                   1
#define LWIP_IPV6_FRAG                  1
#define LWIP_IPV6_REASS                 1
#define LWIP_IPV6_SCOPES                1
#define LWIP_IPV6_DUP_DETECT_ATTEMPTS   1
#define LWIP_IPV6_NUM_ADDRESSES         3
#define MEMP_NUM_IP6_REASSDATA          5
#define MEMP_NUM_MLD6_GROUP             4
#endif

/* ---- 调试 ---- */
#ifdef CONFIG_NET_LWIP_DEBUG
#define LWIP_DEBUG              1
#else
#define LWIP_DEBUG              0
#endif

/* ---- Stats ---- */
#define LWIP_STATS              0
#define LWIP_STATS_DISPLAY      0

/* ---- Misc ---- */
#define LWIP_PROVIDE_ERRNO      1
