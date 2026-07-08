/**
 * @file spi_core.h
 * @author ATShining (1358745329@qq.com)
 * @brief SPI 子系统核心接口 — 总线抽象、chardev 集成、ioctl 命令
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <chardev.h>
#include <semaphore.h>
#include <message_queue.h>
#include <mutex.h>
#include <ref.h>

/* 前向声明 */
typedef struct mk_spi_bus     mk_spi_bus_t;
typedef struct mk_spi_bus_ops mk_spi_bus_ops_t;

/* ================================================================
 * SPI 配置结构体
 * ================================================================ */

/* ---- 平台无关的 SPI 配置枚举（MK_ 前缀避免与 BSP 头文件冲突）---- */

#define MK_SPI_MODE_SLAVE   0   /*!< 从机模式 */
#define MK_SPI_MODE_MASTER  1   /*!< 主机模式 */

#define MK_SPI_DIR_2LINES   0   /*!< 全双工 */
#define MK_SPI_DIR_2LINES_RXONLY 1 /*!< 单线接收 */
#define MK_SPI_DIR_1LINE_RX 2   /*!< 单线接收 (简化) */
#define MK_SPI_DIR_1LINE_TX 3   /*!< 单线发送 (简化) */

#define MK_SPI_DATASIZE_8   0   /*!< 8 位数据帧 */
#define MK_SPI_DATASIZE_16  1   /*!< 16 位数据帧 */

#define MK_SPI_CPOL_LOW     0   /*!< 空闲时 SCK 低电平 */
#define MK_SPI_CPOL_HIGH    1   /*!< 空闲时 SCK 高电平 */

#define MK_SPI_CPHA_1EDGE   0   /*!< 第一个边沿采样 */
#define MK_SPI_CPHA_2EDGE   1   /*!< 第二个边沿采样 */

#define MK_SPI_FIRSTBIT_MSB 0   /*!< 高位先发 */
#define MK_SPI_FIRSTBIT_LSB 1   /*!< 低位先发 */

#define MK_SPI_NSS_SOFT     0   /*!< 软件 NSS */
#define MK_SPI_NSS_HARD     1   /*!< 硬件 NSS */

/* prescaler: 0=2分频, 1=4, 2=8, 3=16, 4=32, 5=64, 6=128, 7=256 */
#define MK_SPI_PRESCALER_2   0
#define MK_SPI_PRESCALER_4   1
#define MK_SPI_PRESCALER_8   2
#define MK_SPI_PRESCALER_16  3
#define MK_SPI_PRESCALER_32  4
#define MK_SPI_PRESCALER_64  5
#define MK_SPI_PRESCALER_128 6
#define MK_SPI_PRESCALER_256 7

/**
 * @brief SPI 配置参数（使用平台无关枚举值）
 *
 * 各板卡 SPI 驱动在 configure() 回调中将这些通用值映射到具体硬件寄存器。
 * 驱动应校验不支持的值并返回错误。
 */
typedef struct mk_spi_config
{
    uint16_t mode;       //!< MK_SPI_MODE_MASTER / MK_SPI_MODE_SLAVE
    uint16_t direction;  //!< MK_SPI_DIR_2LINES 等
    uint16_t data_size;  //!< MK_SPI_DATASIZE_8 / MK_SPI_DATASIZE_16
    uint16_t cpol;       //!< MK_SPI_CPOL_LOW / MK_SPI_CPOL_HIGH
    uint16_t cpha;       //!< MK_SPI_CPHA_1EDGE / MK_SPI_CPHA_2EDGE
    uint16_t first_bit;  //!< MK_SPI_FIRSTBIT_MSB / MK_SPI_FIRSTBIT_LSB
    uint16_t prescaler;  //!< MK_SPI_PRESCALER_2 .. MK_SPI_PRESCALER_256
    uint16_t nss;        //!< MK_SPI_NSS_SOFT / MK_SPI_NSS_HARD
    uint16_t crc_poly;   //!< CRC 多项式 (0 = 禁用 CRC)
} mk_spi_config_t;

/**
 * @brief CS 片选控制回调 (由 SPI 驱动提供，供上层设备驱动调用)
 *
 * 当设备树中未指定 cs-gpios 时，设备驱动通过此接口控制硬件 NSS/SSI。
 * @param bus     SPI 总线
 * @param assert  1=拉低选中, 0=拉高释放
 */
typedef void (*mk_spi_cs_control_fn)(mk_spi_bus_t *bus, int assert);

/* ================================================================
 * SPI 传输描述符
 * ================================================================ */

/**
 * @brief 单次 SPI 传输描述
 *
 * 全双工传输：tx_buf 和 rx_buf 同时有效。
 * 半双工发送：仅 tx_buf 有效 (rx_buf = NULL)，发送 0xFF 占位。
 * 半双工接收：仅 rx_buf 有效 (tx_buf = NULL)，发送 0xFF 做时钟。
 */
typedef struct mk_spi_transfer
{
    const uint8_t *tx_buf;  //!< 发送缓冲区 (NULL = 发送 0xFF)
    uint8_t       *rx_buf;  //!< 接收缓冲区 (NULL = 丢弃接收)
    size_t         len;     //!< 传输字节数
} mk_spi_transfer_t;

/* ================================================================
 * SPI 总线信息（只读状态）
 * ================================================================ */

/**
 * @brief SPI 总线运行状态信息
 */
typedef struct mk_spi_bus_info
{
    int  tx_queue_count;  //!< TX 完成队列中待处理信号数
    int  rx_queue_count;  //!< RX 队列中已接收字节数
    bool_t is_busy;         //!< 总线是否正在传输中
    int  irq_enabled;     //!< 中断模式：1=中断, 0=轮询
} mk_spi_bus_info_t;

/* ================================================================
 * SPI 总线与驱动操作接口
 * ================================================================ */

/**
 * @brief SPI 驱动必须实现的硬件操作接口
 */
struct mk_spi_bus_ops
{
    /**
     * @brief 硬件初始化（GPIO、RCC、SPI_Init）
     * @return 0 成功，负值失败
     */
    int  (*init)(mk_spi_bus_t *bus);

    /**
     * @brief 硬件去初始化
     */
    void (*deinit)(mk_spi_bus_t *bus);

    /**
     * @brief 应用 SPI 配置到硬件
     * @return 0 成功，负值失败
     */
    int  (*configure)(mk_spi_bus_t *bus, const mk_spi_config_t *cfg);

    /**
     * @brief 轮询模式传输
     *
     * 逐字节阻塞发送/接收直到 len 字节完成。
     *
     * @return 传输字节数，负值失败
     */
    int  (*transfer_poll)(mk_spi_bus_t *bus, const uint8_t *tx,
                           uint8_t *rx, size_t len);

    /**
     * @brief 启动中断模式传输
     *
     * 配置中断使能，第一个字节发送后由 ISR 接管。
     * 核心层调用后通过 mk_sem_wait(&bus->transfer_done) 等待完成。
     *
     * @return 0 成功启动，负值失败
     */
    int  (*transfer_start)(mk_spi_bus_t *bus);

    /**
     * @brief 切换中断/轮询模式
     *
     * @param irq_mode 1=中断模式, 0=轮询模式
     * @return 0 成功，负值失败
     */
    int  (*set_mode)(mk_spi_bus_t *bus, int irq_mode);

    /**
     * @brief CS 片选控制（可选 — 硬件 NSS/SSI 操作）
     *
     * 当设备树未指定 cs-gpios 时，设备驱动通过此回调控制片选。
     * 驱动若不支持（例如仅 GPIO CS），可设为 NULL。
     *
     * @param bus    SPI 总线
     * @param assert 1=拉低选中, 0=拉高释放
     */
    void (*cs_control)(mk_spi_bus_t *bus, int assert);
};

/**
 * @brief SPI 总线实例
 */
struct mk_spi_bus
{
    mk_slist_head_t   node;       //!< 全局总线链表节点
    int            bus_id;     //!< 总线编号 (0=SPI1, 1=SPI2, 2=SPI3)
    const char    *name;       //!< 总线名称 ("spi0", "spi1", "spi2")
    void          *hw_base;    //!< 硬件基址 (SPI_TypeDef*)
    void          *driver_priv; //!< 驱动私有数据
    mk_spi_config_t   config;     //!< 当前硬件配置
    const mk_spi_bus_ops_t *ops;  //!< 硬件操作接口

    /* 同步 */
    mk_mutex_t        lock;           //!< 互斥锁（保护传输 + 配置修改）
    mk_ref_counter_t  ref;            //!< 引用计数

    /* 传输状态机（核心层管理） */
    const uint8_t *cur_tx;     //!< 当前传输 TX 缓冲区
    uint8_t       *cur_rx;     //!< 当前传输 RX 缓冲区
    size_t         cur_len;    //!< 当前传输总长度
    size_t         cur_pos;    //!< 当前传输位置
    bool_t          in_progress; //!< 传输进行中标志（信息性）
    int            irq_mode;   //!< 当前模式：1=中断, 0=轮询

    /* 中断模式数据队列 */
    mk_message_queue_t  rx_mq;       //!< 接收数据队列
    mk_message_queue_t  tx_done_mq;  //!< TX 完成信号队列
    mk_semaphore_t   transfer_done;  //!< 传输完成信号量

    /* 字符设备接口 */
    mk_chardev_t      dev;        //!< 嵌入式字符设备
};

/* ================================================================
 * SPI 核心 API
 * ================================================================ */

/**
 * @brief 注册 SPI 总线
 *
 * 验证参数，初始化同步对象，注册内嵌的 chardev，加入全局总线列表。
 * 重复 bus_id 或 name 返回 -EEXIST。
 * 内部持有 spi_bus_list_lock mutex 保护链表并发访问。
 *
 * @param bus SPI 总线指针
 * @return 0 成功，负值失败
 */
int mk_spi_bus_register(mk_spi_bus_t *bus);

/**
 * @brief 注销 SPI 总线
 *
 * 从全局总线列表中移除总线并注销内嵌 chardev。
 * 调用者需确保引用计数为 0（所有 _put 已调用）。
 *
 * @param bus SPI 总线指针
 * @return 0 成功，负值失败
 */
int mk_spi_bus_unregister(mk_spi_bus_t *bus);

/**
 * @brief 释放 SPI 总线引用
 *
 * 对应 mk_spi_bus_find/mk_spi_bus_find_by_name 获取的引用。
 * 每次 find 调用成功后必须配对调用 put。
 *
 * @param bus SPI 总线指针（可为 NULL）
 */
void mk_spi_bus_put(mk_spi_bus_t *bus);

/**
 * @brief 按 bus_id 查找总线
 *
 * 内部持有 spi_bus_list_lock mutex 保护链表遍历，
 * 成功时递增引用计数。调用者使用完毕后必须调用 mk_spi_bus_put。
 *
 * @param bus_id 总线编号 (0/1/2)
 * @return 找到返回总线指针，否则 NULL
 */
mk_spi_bus_t *mk_spi_bus_find(int bus_id);

/**
 * @brief 按名称查找总线
 *
 * 内部持有 spi_bus_list_lock mutex 保护链表遍历，
 * 成功时递增引用计数。调用者使用完毕后必须调用 mk_spi_bus_put。
 *
 * @param name 总线名称 ("spi0"/"spi1"/"spi2")
 * @return 找到返回总线指针，否则 NULL
 */
mk_spi_bus_t *mk_spi_bus_find_by_name(const char *name);

/**
 * @brief 执行 SPI 传输
 *
 * 根据 bus->irq_mode 选择中断或轮询路径。
 * 传输期间标记 in_progress，并发传输返回 -EBUSY。
 *
 * @param bus   SPI 总线
 * @param tx    发送数据 (可为 NULL)
 * @param rx    接收缓冲区 (可为 NULL)
 * @param len   传输字节数
 * @param flags 模式标志 (O_NONBLOCK 等)
 * @return 传输字节数，负值失败
 */
int mk_spi_transfer(mk_spi_bus_t *bus, const uint8_t *tx, uint8_t *rx,
                 size_t len, int flags);

/**
 * @brief ISR 回调：接收到一个字节
 *
 * 由驱动 ISR 调用。将数据写入 cur_rx（若非 NULL），
 * 并存入 rx_mq 消息队列。
 *
 * @param bus  SPI 总线
 * @param data 接收到的字节
 */
void mk_spi_core_isr_rx(mk_spi_bus_t *bus, uint8_t data);

/**
 * @brief ISR 回调：获取下一个待发送字节
 *
 * 由驱动 ISR 调用。返回当前期望发送的字节，并推进 cur_pos。
 * 当 cur_pos == cur_len 时，发出 tx_done_mq 信号并
 * mk_sem_post_from_isr(&bus->transfer_done) 唤醒等待线程。
 *
 * @param bus SPI 总线
 * @return 下一个待发送的字节
 */
uint8_t mk_spi_core_isr_tx(mk_spi_bus_t *bus);

/* ================================================================
 * SPI ioctl 命令
 * ================================================================ */

/**
 * @brief 设置 SPI 配置
 * @arg const mk_spi_config_t* 新配置
 */
#define MK_SPI_IOC_SET_CONFIG  0x10

/**
 * @brief 获取当前 SPI 配置
 * @arg mk_spi_config_t* 当前配置输出
 */
#define MK_SPI_IOC_GET_CONFIG  0x11

/**
 * @brief 执行全双工 SPI 传输
 * @arg mk_spi_transfer_t* 传输描述符
 */
#define MK_SPI_IOC_TRANSFER    0x20

/**
 * @brief 设置中断/轮询模式
 * @arg int* 0=轮询, 1=中断。未启用 CONFIG_SPI_INTERRUPT 时返回 -ENOSYS
 */
#define MK_SPI_IOC_SET_MODE    0x30

/**
 * @brief 获取当前中断/轮询模式
 * @arg int* 模式值输出
 */
#define MK_SPI_IOC_GET_MODE    0x31

/**
 * @brief 获取总线运行状态信息
 * @arg mk_spi_bus_info_t* 状态信息输出
 */
#define MK_SPI_IOC_GET_BUS_INFO 0x40

/**
 * @brief 设置 SPI 速度 (预分频值)
 * @arg uint16_t* 预分频值 (SPI_BaudRatePrescaler_xxx)
 */
#define MK_SPI_IOC_SET_SPEED   0x50

/**
 * @brief 获取 SPI 速度 (预分频值)
 * @arg uint16_t* 预分频值输出
 */
#define MK_SPI_IOC_GET_SPEED   0x51
