/**
 * @file stellaris_enet.c
 * @brief stellaris_enet 以太网 MAC 驱动 (QEMU netduino2)
 *
 * Luminary Micro Stellaris Cortex-M3 以太网 MAC 模拟实现。
 * MMIO: 0x40028000, IRQ: 61 (NVIC)
 *
 * 寄存器布局 (FIFO 模式, 无 DMA 描述符):
 *   RIS(0x00)   - 原始中断状态 (R) / 中断应答 (W1C)
 *   IM(0x04)    - 中断屏蔽
 *   RCTL(0x08)  - 接收控制
 *   TCTL(0x0C)  - 发送控制
 *   DATA(0x10)  - TX/RX FIFO 数据端口 (32-bit)
 *   IA0(0x14)   - MAC 地址 [0:3]
 *   IA1(0x18)   - MAC 地址 [4:5]
 *   THR(0x1C)   - TX FIFO 阈值
 *   NP(0x34)    - RX FIFO 中数据包数量
 *   TR(0x38)    - 发送请求 (写 1 触发)
 *
 * 参考:
 *   ~/tool/qemu-10.0.10/docs/netduino2-ethernet.md
 *   lwIP contrib/examples/ethernetif/ethernetif.c
 */

#include "netif.h"

#include <util.h>
#include <auto_call.h>
#include <kmem.h>
#include <irq.h>
#include <cpulock.h>
#include <arch.h>

/* HardTree */
#define MK_HT_COMPAT  stellaris_enet
#include "htree/mk_hardtree.h"
#include "htree/mk_hardtree_driver.h"
#define ENET_NODE  MK_HT_INST(stellaris_enet, 0)
#include <printk.h>
#include <err.h>

#include "lwip/pbuf.h"
#include "lwip/stats.h"
#include "lwip/snmp.h"
#include "lwip/etharp.h"
#include "lwip/tcpip.h"

/* ================================================================
 * 寄存器定义
 * ================================================================ */

#define ENET_BASE  ((uint32_t)MK_HT_NODE_PROP_ELEM(ENET_NODE, reg, 0, 0))
#define ENET_IRQ   ((int)MK_HT_NODE_PROP_ELEM(ENET_NODE, irq, 0, 0))

#define ENET_RIS               0x00
#define ENET_IM                0x04
#define ENET_RCTL              0x08
#define ENET_TCTL              0x0C
#define ENET_DATA              0x10
#define ENET_IA0               0x14
#define ENET_IA1               0x18
#define ENET_THR               0x1C
#define ENET_NP                0x34
#define ENET_TR                0x38

/* 中断位 */
#define SE_INT_RX              0x01
#define SE_INT_TXER            0x02
#define SE_INT_TXEMP           0x04
#define SE_INT_FOV             0x08
#define SE_INT_RXER            0x10

/* RCTL */
#define SE_RCTL_RXEN           0x01
#define SE_RCTL_AMUL           0x02
#define SE_RCTL_PRMS           0x04
#define SE_RCTL_BADCRC         0x08
#define SE_RCTL_RSTFIFO        0x10

/* TCTL */
#define SE_TCTL_TXEN           0x01
#define SE_TCTL_PADEN          0x02
#define SE_TCTL_CRC            0x04
#define SE_TCTL_DUPLEX         0x08

/* ================================================================
 * 寄存器访问
 * ================================================================ */

static inline uint32_t enet_reg_read(uint32_t offset)
{
    return *(volatile uint32_t *)(ENET_BASE + offset);
}

static inline void enet_reg_write(uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(ENET_BASE + offset) = value;
}

/* ================================================================
 * 驱动私有数据结构
 * ================================================================ */

struct stellaris_enet {
    mk_netif_t      netif;           /**< 嵌入的 mk_netif */
    mk_mutex_t     *tx_mutex;        /**< 发送锁 */
};

#define DRV_MAC_IFNAME0  'e'
#define DRV_MAC_IFNAME1  'n'

/* 驱动实例 (单例: QEMU netduino2 只有一个网卡) */
static struct stellaris_enet *g_enet = NULL;
static bool_t g_enet_added = FALSE;  /**< 防止重复 netif_add */

/* ================================================================
 * low_level_init — 硬件初始化
 * ================================================================ */

static void low_level_init(struct netif *netif)
{
    struct stellaris_enet *drv = (struct stellaris_enet *)netif->state;
    uint32_t mac_lo, mac_hi;

    /* 1. 从 IA0/IA1 读取 QEMU 预置的 MAC 地址 */
    mac_lo = enet_reg_read(ENET_IA0);
    mac_hi = enet_reg_read(ENET_IA1);

    netif->hwaddr[0] = (mac_lo >> 0)  & 0xFF;
    netif->hwaddr[1] = (mac_lo >> 8)  & 0xFF;
    netif->hwaddr[2] = (mac_lo >> 16) & 0xFF;
    netif->hwaddr[3] = (mac_lo >> 24) & 0xFF;
    netif->hwaddr[4] = mac_hi & 0xFF;
    netif->hwaddr[5] = (mac_hi >> 8) & 0xFF;

    netif->hwaddr_len = ETHARP_HWADDR_LEN;

    /* 将 MAC 写回 IA0/IA1 (确保一致性) */
    enet_reg_write(ENET_IA0, mac_lo);
    enet_reg_write(ENET_IA1, mac_hi);

    /* 2. 配置 netif */
    netif->mtu  = 1500;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_LINK_UP;

    /* 3. 复位 RX FIFO */
    enet_reg_write(ENET_RCTL, SE_RCTL_RSTFIFO);
    for (volatile int i = 0; i < 1000; i++) { /* 等待复位完成 */ }

    /* 4. 屏蔽所有中断 */
    enet_reg_write(ENET_IM, 0x00);

    /* 5. 使能接收 (RXEN + BADCRC 拒绝坏帧) */
    enet_reg_write(ENET_RCTL, SE_RCTL_RXEN | SE_RCTL_BADCRC);

    /* 6. 使能发送 (TXEN + PADEN + CRC + DUPLEX) */
    enet_reg_write(ENET_TCTL, SE_TCTL_TXEN | SE_TCTL_PADEN |
                   SE_TCTL_CRC | SE_TCTL_DUPLEX);

    /* 7. 只启用 RX 中断 */
    enet_reg_write(ENET_IM, SE_INT_RX);

    mk_printkln("stellaris_enet: MAC %02x:%02x:%02x:%02x:%02x:%02x, IRQ %d",
                netif->hwaddr[0], netif->hwaddr[1], netif->hwaddr[2],
                netif->hwaddr[3], netif->hwaddr[4], netif->hwaddr[5],
                ENET_IRQ);
}

/* ================================================================
 * low_level_output — 发送数据包
 * ================================================================ */

static err_t low_level_output(struct netif *netif, struct pbuf *p)
{
    struct stellaris_enet *drv = (struct stellaris_enet *)netif->state;
    struct pbuf *q;
    uint32_t word;
    int remaining;
    const uint8_t *ptr;

    if (p == NULL) {
        return ERR_ARG;
    }

    /* 发送锁 (互斥) */
    if (mk_mutex_lock(drv->tx_mutex) != 0) {
        return ERR_IF;
    }

    /* 写帧长度到 DATA (低 16 位有效) */
    enet_reg_write(ENET_DATA, p->tot_len & 0xFFFF);

    /* 遍历 pbuf 链，每 4 字节写一次 DATA */
    for (q = p; q != NULL; q = q->next) {
        ptr = (const uint8_t *)q->payload;
        remaining = q->len;

        /* 以 32-bit 对齐写入 */
        while (remaining >= 4) {
            word = ptr[0] | ((uint32_t)ptr[1] << 8) |
                   ((uint32_t)ptr[2] << 16) | ((uint32_t)ptr[3] << 24);
            enet_reg_write(ENET_DATA, word);
            ptr += 4;
            remaining -= 4;
        }

        /* 处理尾部不足 4 字节的部分 */
        if (remaining > 0) {
            word = 0;
            for (int i = 0; i < remaining; i++) {
                word |= ((uint32_t)ptr[i]) << (i * 8);
            }
            enet_reg_write(ENET_DATA, word);
        }
    }

    /* 触发发送 (QEMU 中 TX 同步完成，无需等待中断) */
    enet_reg_write(ENET_TR, 1);
    mk_mutex_unlock(drv->tx_mutex);

#if LWIP_STATS
    LINK_STATS_INC(link.xmit);
#endif
    return ERR_OK;
}

/* ================================================================
 * ISR — 接收中断处理
 * ================================================================ */

static void stellaris_enet_isr(mk_irq_entry_t *irq)
{
    struct stellaris_enet *drv = (struct stellaris_enet *)irq->priv;
    uint32_t status = enet_reg_read(ENET_RIS);

    /* ---- RX 中断 ---- */
    if (status & SE_INT_RX) {
        /* 一次性诊断: 确认 ISR 正常触发 */
        static int rx_count = 0;
        if (rx_count == 0) {
            mk_printkln("stellaris_enet: first RX interrupt!");
            rx_count = 1;
        }

        /* 处理 RX FIFO 中所有待处理包 */
        uint32_t np = enet_reg_read(ENET_NP);

        while (np > 0) {
            /* 读包长度 (第一个 word) */
            uint32_t len = enet_reg_read(ENET_DATA) & 0xFFFF;

            if (len > 0 && len <= 1536) {
                struct pbuf *p = pbuf_alloc(PBUF_RAW, len, PBUF_POOL);

                if (p != NULL) {
                    struct pbuf *q;
                    uint8_t *dst;
                    uint32_t word;
                    int remaining, copy_len;

                    /* 逐 word 读帧数据 */
                    for (q = p; q != NULL; q = q->next) {
                        dst = (uint8_t *)q->payload;
                        remaining = q->len;

                        while (remaining >= 4) {
                            word = enet_reg_read(ENET_DATA);
                            dst[0] = word & 0xFF;
                            dst[1] = (word >> 8) & 0xFF;
                            dst[2] = (word >> 16) & 0xFF;
                            dst[3] = (word >> 24) & 0xFF;
                            dst += 4;
                            remaining -= 4;
                        }

                        if (remaining > 0) {
                            word = enet_reg_read(ENET_DATA);
                            copy_len = remaining;
                            for (int i = 0; i < copy_len; i++) {
                                dst[i] = (word >> (i * 8)) & 0xFF;
                            }
                        }
                    }

                    /* 将包提交给 lwIP (tcpip_input 线程安全) */
                    if (tcpip_input(p, &drv->netif.lwip_netif) != ERR_OK) {
                        pbuf_free(p);
                    }
#if LWIP_STATS
                    LINK_STATS_INC(link.recv);
#endif
                } else {
                    /* 内存不足，丢弃包：读掉 FIFO 中的数据 */
                    uint32_t words = (len + 3) / 4;
                    for (uint32_t i = 0; i <= words; i++) {
                        (void)enet_reg_read(ENET_DATA);
                    }
                    mk_printkln("stellaris_enet: RX drop (OOM, len=%lu)", len);
#if LWIP_STATS
                    LINK_STATS_INC(link.memerr);
                    LINK_STATS_INC(link.drop);
#endif
                }
            } else {
                /* 非法长度: 丢弃 */
                (void)enet_reg_read(ENET_DATA); /* 跳过长度字 */
            }

            /* 读 RIS 确认此包已处理 */
            enet_reg_read(ENET_RIS);
            np = enet_reg_read(ENET_NP);
        }

        /* 应答 RX 中断 */
        enet_reg_write(ENET_RIS, SE_INT_RX);
    }

    /* ---- TX 完成 (QEMU 中 TX 同步，TXEMP 仅记录) ---- */
    if (status & SE_INT_TXEMP) {
        enet_reg_write(ENET_RIS, SE_INT_TXEMP);
    }

    /* ---- 错误处理 ---- */
    if (status & (SE_INT_TXER | SE_INT_FOV | SE_INT_RXER)) {
        mk_printkln("stellaris_enet: error RIS=0x%08lx", status);
        /* 应答错误位 */
        enet_reg_write(ENET_RIS, status & (SE_INT_TXER | SE_INT_FOV | SE_INT_RXER));
    }
}

/* ================================================================
 * netif 初始化回调 (由 netif_add 调用)
 * ================================================================ */

static err_t stellaris_enet_netif_init(struct netif *netif)
{
    struct stellaris_enet *drv = (struct stellaris_enet *)netif->state;

    netif->name[0] = DRV_MAC_IFNAME0;
    netif->name[1] = DRV_MAC_IFNAME1;

#if LWIP_IPV4
    netif->output = etharp_output;
#endif
    netif->linkoutput = low_level_output;

    low_level_init(netif);

    LWIP_UNUSED_ARG(drv);
    return ERR_OK;
}

/* ================================================================
 * 驱动注册 (MK_INIT_HIGH_HAD, prio 103)
 * ================================================================ */

static void stellaris_enet_init(void)
{
    struct stellaris_enet *drv;

    /* device tree driven */

    mk_printkln("stellaris_enet: initializing driver...");

    /* 立即屏蔽设备所有中断，防止 QEMU 复位状态下触发 spurious IRQ */
    enet_reg_write(ENET_IM, 0x00);
    enet_reg_write(ENET_RIS, 0xFF);  /* 清除 pending 中断 */

    /* 分配驱动结构 */
    drv = (struct stellaris_enet *)mk_kmem_alloc(sizeof(struct stellaris_enet));
    if (drv == NULL) {
        mk_printkln("stellaris_enet: failed to allocate driver struct");
        return;
    }
    memset(drv, 0, sizeof(*drv));

    /* 创建发送锁 */
    drv->tx_mutex = mk_mutex_create();
    if (drv->tx_mutex == NULL) {
        mk_kmem_free(drv);
        return;
    }

    /* 填充 mk_netif */
    drv->netif.name[0] = 'e';
    drv->netif.name[1] = 'n';
    drv->netif.name[2] = '0';
    drv->netif.name[3] = '\0';

    /* 分配 IRQ 61 */
    if (!mk_irq_alloc(ENET_IRQ, drv, stellaris_enet_isr)) {
        mk_printkln("stellaris_enet: failed to allocate IRQ %d", ENET_IRQ);
        mk_mutex_destroy(drv->tx_mutex);
        mk_kmem_free(drv);
        return;
    }

    /* 注册到 netif 框架 */
    if (mk_netif_register(&drv->netif) != 0) {
        mk_printkln("stellaris_enet: failed to register netif");
        mk_irq_free(ENET_IRQ);
        mk_mutex_destroy(drv->tx_mutex);
        mk_kmem_free(drv);
        return;
    }

    /* 保存全局引用 (ISR 需要) */
    g_enet = drv;

    /* netif_add 推迟到 mk_netif_init_all (STAGE2) 中调用，
     * 因为此时 lwip_init() 还未执行 (它在 STAGE1, prio 108)。 */
    mk_printkln("stellaris_enet: driver registered (MMIO 0x%08x, IRQ %d)",
                ENET_BASE, ENET_IRQ);
}

MK_INIT_HIGH_HAD(stellaris_enet_init);

/* ================================================================
 * 对外接口: 由 mk_netif_init_all (STAGE2) 调用
 * ================================================================ */

/**
 * @brief 将 stellaris_enet 注册到 lwIP
 *
 * 由 mk_netif_init_all() 在 lwip_init() 之后调用。
 */
int stellaris_enet_add_to_lwip(mk_netif_t *nif)
{
    struct stellaris_enet *drv;
    struct netif *lwip_nif;
    ip4_addr_t ipaddr, netmask, gw;

    if (nif == NULL || g_enet == NULL) return -EINVAL;
    if (g_enet_added) {
        mk_printkln("stellaris_enet: already added to lwIP, skip");
        return 0;
    }
    drv = g_enet;

    lwip_nif = &nif->lwip_netif;
    IP4_ADDR(&ipaddr, 0, 0, 0, 0);
    IP4_ADDR(&netmask, 0, 0, 0, 0);
    IP4_ADDR(&gw, 0, 0, 0, 0);

    if (netif_add(lwip_nif, &ipaddr, &netmask, &gw, drv,
                  stellaris_enet_netif_init, tcpip_input) == NULL) {
        mk_printkln("stellaris_enet: netif_add failed");
        mk_irq_free(ENET_IRQ);
        mk_mutex_destroy(drv->tx_mutex);
        mk_kmem_free(drv);
        g_enet = NULL;
        return -ENOMEM;
    }

    /* 现在 lwIP 已初始化，安全使能 IRQ */
    mk_irq_enable(ENET_IRQ);
    g_enet_added = TRUE;

    return 0;
}

