/**
 * @file i2c_core.h
 * @author ATShining (1358745329@qq.com)
 * @brief I2C 子系统核心接口 — 总线抽象、chardev 集成、ioctl 命令
 * @version 0.1
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <chardev.h>
#include <semaphore.h>
#include <mutex.h>
#include <ref.h>

/* ================================================================
 * I2C 速度常量
 * ================================================================ */

#define I2C_SPEED_STANDARD  100000  //!< 标准模式：100 kHz
#define I2C_SPEED_FAST      400000  //!< 快速模式：400 kHz

/* ================================================================
 * I2C 寻址模式
 * ================================================================ */

#define I2C_ADDRESSING_7BIT  0      //!< 7 位地址模式
#define I2C_ADDRESSING_10BIT 1      //!< 10 位地址模式

/* ================================================================
 * I2C 消息标志
 * ================================================================ */

#define I2C_M_RD     0x0001   //!< 从机读取（默认：写入）
#define I2C_M_TEN    0x0010   //!< 10 位地址（默认：7 位）
#define I2C_M_NOSTOP 0x0100   //!< 消息后不发送 STOP（REPEATED START 将跟随）

/* ================================================================
 * I2C 配置结构体
 * ================================================================ */

/**
 * @brief I2C 总线配置参数
 */
typedef struct mk_i2c_config
{
    uint32_t speed;       //!< 总线速率 (Hz)，100000 或 400000
    uint16_t addressing;  //!< 寻址模式：I2C_ADDRESSING_7BIT / I2C_ADDRESSING_10BIT
} mk_i2c_config_t;

/* ================================================================
 * I2C 消息描述符
 * ================================================================ */

/**
 * @brief 单条 I2C 消息
 *
 * 一次 I2C 传输由一个或多个消息组成。每个消息携带独立的地址、
 * 方向和标志。
 *
 * 组合传输示例（典型 EEPROM 寄存器读取）：
 *   msg[0]: {addr, flags=0, len=1, buf=&reg_addr}          // 写寄存器地址
 *   msg[1]: {addr, flags=I2C_M_RD, len=N, buf=&data[0]}    // 读 N 字节
 */
typedef struct mk_i2c_msg
{
    uint16_t addr;    //!< 从机地址（7 位地址右对齐于 bit0，10 位地址于 bit0-9）
    uint16_t flags;   //!< 标志 (I2C_M_RD / I2C_M_TEN / I2C_M_NOSTOP)
    uint16_t len;     //!< 数据长度（字节数）
    uint8_t *buf;     //!< 数据缓冲区（写入时为发送源，读取时为接收目标）
} mk_i2c_msg_t;

/* ================================================================
 * I2C 传输描述符（用于 IOCTL）
 * ================================================================ */

/**
 * @brief I2C 传输描述
 *
 * 封装一个完整的 I2C 传输，由多条消息组成。
 * 总线上实际表现为：START → msg[0] → [REPEATED START → msg[1] ...] → STOP。
 */
typedef struct mk_i2c_transfer
{
    mk_i2c_msg_t *msgs;   //!< 消息数组
    int        num;    //!< 消息数量
} mk_i2c_transfer_t;

/* ================================================================
 * I2C 总线信息（只读状态）
 * ================================================================ */

/**
 * @brief I2C 总线运行状态
 */
typedef struct mk_i2c_bus_info
{
    bool_t is_busy;       //!< 总线是否正在传输中
    int    irq_enabled;   //!< 中断模式：1=中断, 0=轮询
} mk_i2c_bus_info_t;

/* ================================================================
 * I2C 总线与驱动操作接口
 * ================================================================ */

/* 前向声明 */
typedef struct mk_i2c_bus     mk_i2c_bus_t;
typedef struct mk_i2c_bus_ops mk_i2c_bus_ops_t;

/**
 * @brief I2C 驱动必须实现的硬件操作接口
 */
struct mk_i2c_bus_ops
{
    /**
     * @brief 硬件初始化（GPIO、RCC、I2C_Init）
     * @return 0 成功，负值失败
     */
    int  (*init)(mk_i2c_bus_t *bus);

    /**
     * @brief 硬件去初始化
     */
    void (*deinit)(mk_i2c_bus_t *bus);

    /**
     * @brief 应用 I2C 配置到硬件
     * @return 0 成功，负值失败
     */
    int  (*configure)(mk_i2c_bus_t *bus, const mk_i2c_config_t *cfg);

    /**
     * @brief 轮询模式主传输
     *
     * 同步执行 msgs[0..num-1] 的消息序列。
     * 硬件需实现完整的 START/ADDR/DATA/STOP/REPEATED START 序列。
     *
     * @param bus  I2C 总线
     * @param msgs 消息数组
     * @param num  消息数量
     * @return 传输总字节数，负值失败
     */
    int  (*master_xfer_poll)(mk_i2c_bus_t *bus, mk_i2c_msg_t *msgs, int num);

    /**
     * @brief 启动中断模式主传输
     *
     * 配置中断使能，发送 START 条件后由 ISR 接管。
     * 核心层已设置 cur_msgs/cur_num，ISR 通过 i2c_core_isr_* 辅助函数
     * 管理消息状态机。
     *
     * @return 0 成功启动，负值失败
     */
    int  (*master_xfer_start)(mk_i2c_bus_t *bus);

    /**
     * @brief 切换中断/轮询模式
     *
     * @param irq_mode 1=中断模式, 0=轮询模式
     * @return 0 成功，负值失败
     */
    int  (*set_mode)(mk_i2c_bus_t *bus, int irq_mode);
};

/**
 * @brief I2C 总线实例
 *
 * 每个 I2C 外设由一个 mk_i2c_bus_t 实例表示。
 * 驱动层静态分配，通过 mk_i2c_bus_register() 注册到核心层。
 */
struct mk_i2c_bus
{
    mk_slist_head_t        node;           //!< 全局总线链表节点
    int                 bus_id;         //!< 总线编号 (0=I2C1, 1=I2C2, 2=I2C3)
    const char         *name;           //!< 总线名称 ("i2c0", "i2c1", "i2c2")
    void               *hw_base;        //!< 硬件基址 (I2C_TypeDef*)
    void               *driver_priv;    //!< 驱动私有数据
    mk_i2c_config_t        config;         //!< 当前硬件配置
    const mk_i2c_bus_ops_t *ops;           //!< 硬件操作接口

    /* 同步 */
    mk_mutex_t             lock;           //!< 互斥锁（保护传输 + 配置修改）
    mk_ref_counter_t       ref;            //!< 引用计数

    /* 传输状态机（核心层管理） */
    mk_i2c_msg_t          *cur_msgs;       //!< 当前传输消息数组
    int                 cur_num;        //!< 当前传输消息数量
    int                 cur_msg_idx;    //!< 当前消息索引
    size_t              cur_pos;        //!< 当前消息内字节位置
    uint8_t             cur_addr_phase; //!< 地址阶段：0=待发首字节, 1=10bit低字节, 2=已完成
    bool_t              cur_10bit_read_restart; //!< 10bit读的REPEATED START标志
    bool_t              in_progress;    //!< 传输进行中标志（信息性，由 transfer_lock 保护）
    int                 irq_mode;       //!< 当前模式：1=中断, 0=轮询

    /* 中断模式同步 */
#if IS_ENABLED(CONFIG_I2C_INTERRUPT)
    mk_semaphore_t         transfer_done;  //!< 传输完成信号量
#endif

    /* 字符设备接口 */
    mk_chardev_t           dev;            //!< 嵌入式字符设备
    mk_atomic_t            open_count;     //!< 打开计数，0 时才 deinit
};

/* ================================================================
 * I2C 核心 API
 * ================================================================ */

/**
 * @brief 注册 I2C 总线
 *
 * 验证参数，初始化同步对象，注册内嵌的 chardev，加入全局总线列表。
 * 重复 bus_id 或 name 返回 -EEXIST。
 * 内部持有 i2c_bus_list_lock mutex 保护链表并发访问。
 *
 * @param bus I2C 总线指针
 * @return 0 成功，负值失败
 */
int mk_i2c_bus_register(mk_i2c_bus_t *bus);

/**
 * @brief 注销 I2C 总线
 *
 * 从全局总线列表中移除总线并注销内嵌 chardev。
 * 调用者需确保引用计数为 0（所有 _put 已调用）。
 *
 * @param bus I2C 总线指针
 * @return 0 成功，负值失败
 */
int mk_i2c_bus_unregister(mk_i2c_bus_t *bus);

/**
 * @brief 释放 I2C 总线引用
 *
 * 对应 mk_i2c_bus_find/i2c_bus_find_by_name 获取的引用。
 * 每次 find 调用成功后必须配对调用 put。
 *
 * @param bus I2C 总线指针（可为 NULL）
 */
void mk_i2c_bus_put(mk_i2c_bus_t *bus);

/**
 * @brief 按 bus_id 查找总线
 *
 * 内部持有 i2c_bus_list_lock mutex 保护链表遍历，
 * 成功时递增引用计数。调用者使用完毕后必须调用 mk_i2c_bus_put。
 *
 * @param bus_id 总线编号 (0/1/2)
 * @return 找到返回总线指针，否则 NULL
 */
mk_i2c_bus_t *mk_i2c_bus_find(int bus_id);

/**
 * @brief 按名称查找总线
 *
 * 内部持有 i2c_bus_list_lock mutex 保护链表遍历，
 * 成功时递增引用计数。调用者使用完毕后必须调用 mk_i2c_bus_put。
 *
 * @param name 总线名称 ("i2c0"/"i2c1"/"i2c2")
 * @return 找到返回总线指针，否则 NULL
 */
mk_i2c_bus_t *i2c_bus_find_by_name(const char *name);

/**
 * @brief 执行 I2C 消息传输
 *
 * 根据 bus->irq_mode 选择中断或轮询路径。
 * 传输期间标记 in_progress，并发传输返回 -EBUSY。
 *
 * @param bus   I2C 总线
 * @param msgs  消息数组
 * @param num   消息数量
 * @param flags 模式标志 (O_NONBLOCK 等)
 * @return 传输总字节数，负值失败
 */
int mk_i2c_transfer(mk_i2c_bus_t *bus, mk_i2c_msg_t *msgs, int num, int flags);

/* ================================================================
 * ISR 辅助函数（仅 CONFIG_I2C_INTERRUPT 启用时可用）
 *
 * 驱动 ISR 使用这些函数管理传输消息状态机。
 * 驱动 ISR 检测到硬件事件（START 完成、地址发送完成、
 * 字节发送/接收完成、STOP 完成）后调用对应函数。
 * ================================================================ */

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)

/**
 * @brief 获取当前阶段需要发送的字节（地址或数据）
 *
 * 若地址尚未发送，返回地址字节并推进 cur_addr_phase。
 * 10 位地址需要两个字节（phase 0→1→2），7 位地址单字节（phase 0→2）。
 *
 * @param bus I2C 总线
 * @return 待发送字节
 */
uint8_t mk_i2c_core_isr_get_tx_byte(mk_i2c_bus_t *bus);

/**
 * @brief 存储一个接收到的字节并推进位置
 * @param bus  I2C 总线
 * @param byte 接收到的字节
 */
void i2c_core_isr_put_rx_byte(mk_i2c_bus_t *bus, uint8_t byte);

/**
 * @brief 当前是否为当前消息的最后一个字节
 * @param bus I2C 总线
 * @return TRUE 表示最后一个字节
 */
bool_t i2c_core_isr_is_last_byte(mk_i2c_bus_t *bus);

/**
 * @brief 当前消息的地址阶段是否尚未完成
 * @param bus I2C 总线
 * @return TRUE 表示仍需发送地址
 */
bool_t i2c_core_isr_needs_addr(mk_i2c_bus_t *bus);

/**
 * @brief 当前消息是否为读操作
 * @param bus I2C 总线
 * @return TRUE 表示当前消息为读取
 */
bool_t i2c_core_isr_is_read(mk_i2c_bus_t *bus);

/**
 * @brief 所有消息是否已完成
 * @param bus I2C 总线
 * @return TRUE 表示传输完全结束
 */
bool_t i2c_core_isr_is_msg_done(mk_i2c_bus_t *bus);

/**
 * @brief 推进到下一条消息（REPEATED START 前调用）
 *
 * 重置 cur_pos 和 cur_addr_phase，递增 cur_msg_idx。
 */
void i2c_core_isr_advance_msg(mk_i2c_bus_t *bus);

/**
 * @brief 通知核心层传输成功完成
 *
 * 清除 in_progress 标志，通过 mk_sem_post_from_isr 唤醒等待线程。
 */
void i2c_core_isr_transfer_done(mk_i2c_bus_t *bus);

/**
 * @brief 通知核心层传输出错
 *
 * 清除 in_progress 标志，通过 mk_sem_post_from_isr 唤醒等待线程。
 */
void i2c_core_isr_transfer_error(mk_i2c_bus_t *bus);

#endif /* CONFIG_I2C_INTERRUPT */

/* ================================================================
 * I2C ioctl 命令
 * ================================================================ */

/**
 * @brief 设置 I2C 总线配置
 * @arg const mk_i2c_config_t* 新配置
 */
#define MK_I2C_IOC_SET_CONFIG   0x10

/**
 * @brief 获取当前 I2C 总线配置
 * @arg mk_i2c_config_t* 当前配置输出
 */
#define MK_I2C_IOC_GET_CONFIG   0x11

/**
 * @brief 执行 I2C 消息传输
 * @arg mk_i2c_transfer_t* 传输描述符
 */
#define MK_I2C_IOC_TRANSFER     0x20

/**
 * @brief 设置中断/轮询模式
 * @arg const int* 0=轮询, 1=中断。未启用 CONFIG_I2C_INTERRUPT 时返回 -ENOSYS
 */
#define MK_I2C_IOC_SET_MODE     0x30

/**
 * @brief 获取当前中断/轮询模式
 * @arg int* 模式值输出
 */
#define MK_I2C_IOC_GET_MODE     0x31

/**
 * @brief 获取总线运行状态
 * @arg mk_i2c_bus_info_t* 状态信息输出
 */
#define MK_I2C_IOC_GET_BUS_INFO 0x40
