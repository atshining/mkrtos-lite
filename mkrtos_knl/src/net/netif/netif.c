/**
 * @file netif.c
 * @brief 网络接口管理 + lwIP 初始化
 */

#include "netif.h"

#include <util.h>
#include <auto_call.h>
#include <kmem.h>
#include <err.h>
#include <printk.h>
#include <string.h>

#include "lwip/init.h"
#include "lwip/tcpip.h"
#include "lwip/dhcp.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/ip_addr.h"

#include "../socket/socket_vfs.h"

/* ---- 全局 netif 链表 ---- */
static mk_slist_head_t g_netif_list = SLIST_HEAD_INIT(g_netif_list);
static mk_mutex_t     *g_netif_mutex = NULL;
static int             g_netif_count = 0;

/* ---- netif 注册 ---- */

int mk_netif_register(mk_netif_t *nif)
{
    if (nif == NULL) {
        return -EINVAL;
    }

    if (g_netif_mutex == NULL) {
        g_netif_mutex = mk_mutex_create();
        if (g_netif_mutex == NULL) {
            return -ENOMEM;
        }
    }

    mk_mutex_lock(g_netif_mutex);

    nif->index = g_netif_count++;
    mk_slist_add(&g_netif_list, &nif->node);

    mk_mutex_unlock(g_netif_mutex);

    mk_printkln("netif: registered %s (index %d)", nif->name, nif->index);
    return 0;
}

mk_netif_t *mk_netif_get_default(void)
{
    mk_netif_t *nif = NULL;

    if (g_netif_mutex) {
        mk_mutex_lock(g_netif_mutex);
        if (!mk_slist_is_empty(&g_netif_list)) {
            mk_slist_head_t *first = mk_slist_first(&g_netif_list);
            nif = slist_entry(first, mk_netif_t, node);
        }
        mk_mutex_unlock(g_netif_mutex);
    }

    return nif;
}

mk_netif_t *mk_netif_find_by_name(const char *name)
{
    mk_netif_t *nif = NULL;
    mk_netif_t *pos;

    if (name == NULL || g_netif_mutex == NULL) {
        return NULL;
    }

    mk_mutex_lock(g_netif_mutex);
    mk_slist_foreach(pos, &g_netif_list, node) {
        if (strcmp(pos->name, name) == 0) {
            nif = pos;
            break;
        }
    }
    mk_mutex_unlock(g_netif_mutex);

    return nif;
}

/* ---- lwIP 初始化 (MK_INIT_STAGE1, prio 108) ---- */

/**
 * @brief tcpip_thread wrapper (lwIP 需要 void tcpip_init(void*, void*))
 */

static void mk_lwip_init(void)
{
    tcpip_init(NULL, NULL);

    /* 将 socket fd 集成到 VFS fd 表 (必须在 tcpip_init 之后) */
    mk_socket_vfs_init();

    mk_printkln("lwIP: initialized");
}
MK_INIT_STAGE1(mk_lwip_init);

/* ---- DHCP / Netif 状态回调 (TD#4) ---- */

static void mk_netif_status_callback(struct netif *nif)
{
    if (nif == NULL) return;

    if (netif_is_up(nif) && !ip4_addr_isany(netif_ip4_addr(nif))) {
        mk_printkln("netif: %c%c%d IP=%s GW=%s",
                    nif->name[0], nif->name[1], nif->num,
                    ip4addr_ntoa(netif_ip4_addr(nif)),
                    ip4addr_ntoa(netif_ip4_gw(nif)));
    }
}

/* ---- Netif Bring-up (MK_INIT_STAGE2, prio 109) ---- */

/* 前向声明 stellaris 驱动注册函数 */
#if IS_ENABLED(CONFIG_DRV_STELLARIS_ENET)
extern int stellaris_enet_add_to_lwip(mk_netif_t *nif);
#endif

void mk_netif_init_all(void)
{
    mk_netif_t *def;
    ip4_addr_t ipaddr, netmask, gw;

    def = mk_netif_get_default();
    if (def == NULL) {
        mk_printkln("netif: no interface registered, skipping init");
        return;
    }

    /* 将 netif 注册到 lwIP (netif_add 需要 lwip_init 已执行) */
#if IS_ENABLED(CONFIG_DRV_STELLARIS_ENET)
    if (stellaris_enet_add_to_lwip(def) != 0) {
        mk_printkln("netif: failed to add stellaris_enet to lwIP");
        return;
    }
#endif

    /* 注册状态回调 (DHCP 获取到 IP 时通知) */
    netif_set_status_callback(&def->lwip_netif, mk_netif_status_callback);

    /* 注册默认 netif 到 lwIP */
    netif_set_default(&def->lwip_netif);
    netif_set_up(&def->lwip_netif);

#ifdef CONFIG_NET_DHCP
    mk_printkln("netif: starting DHCP on %s...", def->name);
    dhcp_start(&def->lwip_netif);
#else
    IP4_ADDR(&gw, 192, 168, 1, 1);
    IP4_ADDR(&ipaddr, 192, 168, 1, 100);
    IP4_ADDR(&netmask, 255, 255, 255, 0);
    netif_set_addr(&def->lwip_netif, &ipaddr, &netmask, &gw);
    mk_printkln("netif: static IP 192.168.1.100/24");
#endif

    mk_printkln("netif: %s is up", def->name);
}
MK_INIT_STAGE2(mk_netif_init_all);
