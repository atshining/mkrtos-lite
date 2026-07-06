/**
 * @file netif.h
 * @brief 网络接口 (netif) 管理框架
 *
 * 管理 mk_netif_t 注册/查找，封装 lwIP struct netif。
 * 全局 netif 链表由 mutex 保护。
 */

#pragma once

#include <slist.h>
#include <mutex.h>

#include "lwip/netif.h"
#include "lwip/ip_addr.h"
#include "lwip/etharp.h"

/* ---- 网络设备 ---- */
typedef struct mk_netif {
    mk_slist_head_t  node;           /**< 全局链表节点 */
    struct netif     lwip_netif;     /**< lwIP netif */
    char             name[8];        /**< "en0", "en1", ... */
    int              index;          /**< 0-based 序号 */
    uint8_t          mac_addr[6];    /**< MAC 地址 */
    bool_t           initialized;    /**< 是否已完成 low_level_init */
} mk_netif_t;

/* ---- 全局 API ---- */

/**
 * @brief 注册网络接口到全局链表
 *
 * @param nif 已分配并填充基本字段的 mk_netif_t
 * @return 0 成功，负值失败
 */
int mk_netif_register(mk_netif_t *nif);

/**
 * @brief 获取默认网络接口（第一个注册的 Ethernet 接口）
 */
mk_netif_t *mk_netif_get_default(void);

/**
 * @brief 按名称查找网络接口
 */
mk_netif_t *mk_netif_find_by_name(const char *name);

/**
 * @brief 初始化所有已注册 netif
 *
 * 遍历全局链表，对每个未初始化的 netif：
 *   1. 调用 netif_add() 注册到 lwIP
 *   2. 如果 DHCP 使能，调用 dhcp_start()
 *   3. 调用 netif_set_up()
 * 由 MK_INIT_STAGE2 自动调用。
 */
void mk_netif_init_all(void);
