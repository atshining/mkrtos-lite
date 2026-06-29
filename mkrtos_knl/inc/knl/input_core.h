/**
 * @file input_core.h
 * @author ATShining (1358745329@qq.com)
 * @brief Input 输入子系统核心接口 — 设备抽象、事件缓冲、chardev 集成
 * @version 0.2
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2026
 *
 * 提供:
 *  - 通用输入事件类型 (EV_SYN / EV_KEY / EV_ABS / EV_REL)
 *  - 多点触控 (MT) 协议事件 (ABS_MT_POSITION_X/Y, ABS_MT_TRACKING_ID)
 *  - 输入设备注册与查找 (mk_input_dev_register / mk_input_dev_find)
 *  - 事件上报接口 (mk_input_report_event / mk_input_report_syn)
 *  - 环形缓冲区事件存储
 *  - 阻塞/非阻塞 read，write 事件注入
 *  - chardev 集成 (/dev/inputN)
 *
 * 用法:
 *   // 驱动侧 — 上报 MT 触控事件:
 *   mk_input_report_event(dev, EV_ABS, ABS_MT_TRACKING_ID, 0);
 *   mk_input_report_event(dev, EV_ABS, ABS_MT_POSITION_X, 64);
 *   mk_input_report_event(dev, EV_ABS, ABS_MT_POSITION_Y, 32);
 *   mk_input_report_event(dev, EV_KEY, BTN_TOUCH, 1);
 *   mk_input_report_syn(dev);
 *
 *   // 用户侧 — 读取事件:
 *   struct mk_input_event ev;
 *   read(fd, &ev, sizeof(ev));     // 阻塞
 *   read(fd, &ev, sizeof(ev));     // O_NONBLOCK: -EAGAIN
 *   write(fd, &ev, sizeof(ev));    // 注入测试事件
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <spinlock.h>
#include <semaphore.h>
#include <chardev.h>
#include <ref.h>

/* ================================================================
 * 事件类型 (与 Linux input-event-codes.h 兼容)
 * ================================================================ */

#define EV_SYN   0x00  //!< 同步事件（分隔一组上报事件）
#define EV_KEY   0x01  //!< 按键事件（按下/释放）
#define EV_REL   0x02  //!< 相对坐标事件 (鼠标/滚轮)
#define EV_ABS   0x03  //!< 绝对坐标事件 (触摸屏/摇杆)

/* ================================================================
 * 按键定义
 * ================================================================ */

#define BTN_TOUCH    0x14a  //!< 触控按键 (电容触控按下/抬起)

/* ================================================================
 * 绝对轴定义 — 单点触控
 * ================================================================ */

#define ABS_X             0x00   //!< X 轴绝对坐标
#define ABS_Y             0x01   //!< Y 轴绝对坐标

/* ================================================================
 * 绝对轴定义 — 多点触控 (MT) 协议
 * ================================================================ */

#define ABS_MT_POSITION_X    0x35  //!< MT 触控点 X 坐标
#define ABS_MT_POSITION_Y    0x36  //!< MT 触控点 Y 坐标
#define ABS_MT_TRACKING_ID   0x39  //!< MT 触控点追踪 ID (-1=抬起, >=0=按下)

/* ================================================================
 * 输入事件结构体 (与 Linux struct mk_input_event 兼容)
 * ================================================================ */

/**
 * @brief 单个输入事件
 *
 * 驱动通过 mk_input_report_event() 上报事件，用户态通过
 * chardev read()/write() 读写。每个事件记录类型、代码和值。
 *
 * EV_SYN 事件表示一组报告结束，用户空间通过 EV_SYN 分隔
 * 独立的输入状态帧。
 *
 * sizeof(mk_input_event_t) = 16 字节 (含填充对齐)
 */
typedef struct mk_input_event
{
    uint32_t type;   //!< 事件类型 (EV_SYN / EV_KEY / EV_ABS / EV_REL)
    uint16_t code;   //!< 事件代码 (BTN_TOUCH / ABS_X / ABS_MT_POSITION_X / ...)
    int32_t  value;  //!< 事件值 (0/1 按键, 坐标值, 追踪 ID ...)
} mk_input_event_t;

/* ================================================================
 * 设备信息 (IOCTL 查询)
 * ================================================================ */

/**
 * @brief 输入设备信息
 *
 * 通过 MK_INPUT_IOC_GET_INFO ioctl 查询，描述输入设备的能力
 * 和参数。
 */
typedef struct mk_input_info
{
    char     name[32];       //!< 设备名称 ("GT911 Touchscreen" 等)
    uint16_t ev_bitmask;     //!< 支持的事件类型位掩码 (bit0=EV_SYN, bit1=EV_KEY, ...)
    uint16_t abs_max[4];     //!< ABS 轴最大值 [ABS_X, ABS_Y, ABS_MT_POSITION_X, ABS_MT_POSITION_Y]
    uint16_t abs_min[4];     //!< ABS 轴最小值
} mk_input_info_t;

/* ================================================================
 * 输入设备与驱动操作接口
 * ================================================================ */

/* 前向声明 */
typedef struct mk_input_dev mk_input_dev_t;

/**
 * @brief 输入设备实例
 *
 * 每个输入设备对应一个物理设备（触摸屏、键盘等）。
 * 内嵌 chardev 通过 devfs 暴露为 /dev/inputN 等设备节点。
 *
 * 驱动层负责分配 ev_buf 缓冲区并提供 mk_input_dev_t 实例。
 * 在调用 mk_input_dev_register() 之前，驱动必须设置:
 *   - name, info, ev_buf, buf_size
 */
struct mk_input_dev
{
    mk_slist_head_t   node;         //!< 全局设备链表节点
    const char    *name;         //!< 设备名称 ("input0", "input1", ...)
    mk_input_info_t   info;         //!< 设备信息 (支持的事件类型/坐标范围)

    /* 事件环形缓冲区 */
    mk_spinlock_t     lock;         //!< 缓冲锁 (保护 head/tail/count)
    mk_ref_counter_t  ref;          //!< 引用计数
    mk_input_event_t *ev_buf;       //!< 环形缓冲区指针 (由驱动分配)
    int            buf_size;     //!< 缓冲区容量 (事件数)
    int            head;         //!< 写指针 (模 buf_size)
    int            tail;         //!< 读指针 (模 buf_size)
    int            count;        //!< 当前缓冲事件数

    /* 阻塞读取同步 */
    mk_semaphore_t    read_sem;     //!< 读取信号量 (有事件时 post)
    bool_t         blocking_ready; //!< 阻塞读取是否就绪 (mk_sem_init 已调用)

    void          *driver_priv;  //!< 驱动私有数据

    /* 字符设备接口 */
    mk_chardev_t      dev;          //!< 嵌入式字符设备
};

/* ================================================================
 * Input 核心 API
 * ================================================================ */

/**
 * @brief 注册输入设备
 *
 * 验证参数，初始化锁和信号量，注册内嵌 chardev，
 * 加入全局设备列表。重复 name 返回 -EEXIST。
 * 内部持有 input_dev_list_lock mutex 保护链表并发访问。
 *
 * @pre ev_buf、buf_size、info 必须由调用者设置
 * @param dev 输入设备指针
 * @return 0 成功，负值失败
 */
int mk_input_dev_register(mk_input_dev_t *dev);

/**
 * @brief 注销输入设备
 *
 * 从全局设备列表中移除设备并注销内嵌 chardev。
 * 调用者需确保引用计数为 0（所有 _put 已调用）。
 *
 * @param dev 输入设备指针
 * @return 0 成功，负值失败
 */
int mk_input_dev_unregister(mk_input_dev_t *dev);

/**
 * @brief 释放输入设备引用
 *
 * 对应 mk_input_dev_find 获取的引用。
 * 每次 find 调用成功后必须配对调用 put。
 *
 * @param dev 输入设备指针（可为 NULL）
 */
void mk_input_dev_put(mk_input_dev_t *dev);

/**
 * @brief 按名称查找输入设备
 *
 * 内部持有 input_dev_list_lock mutex 保护链表遍历，
 * 成功时递增引用计数。调用者使用完毕后必须调用 mk_input_dev_put。
 *
 * @param name 设备名称 ("input0", "input1", ...)
 * @return 找到返回设备指针，否则 NULL
 */
mk_input_dev_t *mk_input_dev_find(const char *name);

/**
 * @brief 向输入设备上报一个事件
 *
 * 将事件写入设备的环形缓冲区。如果缓冲区满，
 * 最旧的事件会被覆盖 (生产者消费者模式)。
 * 写入成功后通过 mk_sem_post 唤醒阻塞的读取者。
 *
 * 此函数可由任何上下文调用 (线程或 ISR)。
 *
 * @param dev   输入设备
 * @param type  事件类型 (EV_KEY / EV_ABS / ...)
 * @param code  事件代码 (BTN_TOUCH / ABS_X / ...)
 * @param value 事件值
 * @return 0 成功，负值失败
 */
int mk_input_report_event(mk_input_dev_t *dev, uint16_t type,
                       uint16_t code, int32_t value);

/**
 * @brief 上报 EV_SYN 同步事件
 *
 * 便捷函数，等价于:
 *   mk_input_report_event(dev, EV_SYN, 0, 0);
 *
 * @param dev 输入设备
 * @return 0 成功，负值失败
 */
int mk_input_report_syn(mk_input_dev_t *dev);

/**
 * @brief 启用阻塞读取模式
 *
 * 初始化内部 semaphore，使能阻塞 read() 语义。
 * 必须在 mk_input_dev_register() 之后、首次阻塞 read() 之前调用。
 *
 * 阻塞模式: read(fd, buf, len) 无事件时线程阻塞等待，
 * 直至驱动上报事件后由 mk_sem_post 唤醒。
 *
 * 若不调用此函数，read() 始终为非阻塞语义 (无事件返回 -EAGAIN)。
 *
 * @param dev 输入设备
 */
void mk_input_dev_enable_blocking(mk_input_dev_t *dev);

/* ================================================================
 * Input ioctl 命令
 *
 * 编码空间规划:
 *   0x10-0x1F: 信息查询类
 *   0x20-0x2F: 参数配置类
 * ================================================================ */

/**
 * @brief 获取输入设备信息
 *
 * 查询设备名称、支持的事件类型、坐标范围和按键数量。
 *
 * @arg mk_input_info_t* 输出: 设备信息
 */
#define MK_INPUT_IOC_GET_INFO      0x10

/**
 * @brief 设置 ABS 轴范围
 *
 * 用于在运行时配置坐标映射范围。
 * 值格式: uint16_t[4] = {x_min, x_max, y_min, y_max}
 *
 * @arg const uint16_t* 新范围数组
 */
#define MK_INPUT_IOC_SET_ABS_RANGE 0x20
