cmake_minimum_required(VERSION 3.13)

set(LWIP_DIR ${CMAKE_CURRENT_LIST_DIR}/lwip)
set(PORT_DIR ${CMAKE_CURRENT_LIST_DIR}/port)
set(NETIF_DIR ${CMAKE_CURRENT_LIST_DIR}/netif)
set(SOCKET_DIR ${CMAKE_CURRENT_LIST_DIR}/socket)

# ================================================================
# lwIP 核心源码
# ================================================================

# core/ (排除 altcp 和 IPv6)
file(GLOB LWIP_CORE_SRCS
    ${LWIP_DIR}/src/core/def.c
    ${LWIP_DIR}/src/core/dhcp.c
    ${LWIP_DIR}/src/core/dns.c
    ${LWIP_DIR}/src/core/inet_chksum.c
    ${LWIP_DIR}/src/core/init.c
    ${LWIP_DIR}/src/core/ip.c
    ${LWIP_DIR}/src/core/mem.c
    ${LWIP_DIR}/src/core/memp.c
    ${LWIP_DIR}/src/core/netif.c
    ${LWIP_DIR}/src/core/pbuf.c
    ${LWIP_DIR}/src/core/raw.c
    ${LWIP_DIR}/src/core/stats.c
    ${LWIP_DIR}/src/core/sys.c
    ${LWIP_DIR}/src/core/tcp.c
    ${LWIP_DIR}/src/core/tcp_in.c
    ${LWIP_DIR}/src/core/tcp_out.c
    ${LWIP_DIR}/src/core/timeouts.c
    ${LWIP_DIR}/src/core/udp.c
)

# core/ipv4/
file(GLOB LWIP_IPV4_SRCS
    ${LWIP_DIR}/src/core/ipv4/*.c
)

# api/ (全部包含，lwIP 内部通过 #if LWIP_NETCONN / #if LWIP_SOCKET 条件编译)
file(GLOB LWIP_API_SRCS
    ${LWIP_DIR}/src/api/*.c
)

# core/ipv6/ (条件编译，由 lwipopts.h LWIP_IPV6 控制)
file(GLOB LWIP_IPV6_SRCS
    ${LWIP_DIR}/src/core/ipv6/*.c
)

# netif/ethernet.c
set(LWIP_NETIF_SRCS
    ${LWIP_DIR}/src/netif/ethernet.c
)

# ================================================================
# MKRTOS port 层
# ================================================================
set(PORT_SRCS
    ${PORT_DIR}/sys_arch.c
)

# ================================================================
# Netif 框架 + 驱动
# ================================================================
set(NETIF_FW_SRCS
    ${NETIF_DIR}/netif.c
)

# ================================================================
# Socket 子系统
# ================================================================
set(SOCKET_SRCS
    ${SOCKET_DIR}/socket_vfs.c
    ${SOCKET_DIR}/socket_syscalls.c
)

# ================================================================
# 测试 (仅当 CONFIG_KNL_TEST)
# ================================================================
if(CONFIG_KNL_TEST)
    set(TEST_NET_SRCS
        ${CMAKE_CURRENT_LIST_DIR}/test/test_net.c
    )
else()
    set(TEST_NET_SRCS "")
endif()

# ================================================================
# net 静态库
# ================================================================
add_library(net STATIC
    ${LWIP_CORE_SRCS}
    ${LWIP_IPV4_SRCS}
    ${LWIP_IPV6_SRCS}
    ${LWIP_API_SRCS}
    ${LWIP_NETIF_SRCS}
    ${PORT_SRCS}
    ${NETIF_FW_SRCS}
    ${SOCKET_SRCS}
    ${TEST_NET_SRCS}
)

target_include_directories(net PUBLIC
    ${PORT_DIR}
    ${NETIF_DIR}
    ${SOCKET_DIR}
    ${LWIP_DIR}/src/include
    ${LWIP_DIR}/src/include/lwip
    ${LWIP_DIR}/src/include/netif
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/knl
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/fs
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/arch/${CONFIG_ARCH_STRIP}/inc
)

# 传递 CONFIG_* 宏
target_compile_definitions(net PRIVATE
    $<$<BOOL:${CONFIG_NETWORK}>:CONFIG_NETWORK=1>
)

# 禁用 lwIP 中对某些编译器的特定警告
target_compile_options(net PRIVATE
    -Wno-sign-compare
    -Wno-unused-parameter
    -Wno-unused-function
    -Wno-old-style-declaration
)
