/**
 * @file chardev.h
 * @author ATShining (1358745329@qq.com)
 * @brief 字符设备框架 - 极简设备抽象层
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <spinlock.h>
#include <util.h>

/**
 * @brief 字符设备操作接口
 */
typedef struct chardev_ops
{
    int (*write)(void *priv, const uint8_t *buf, size_t len); //!< 写数据
    int (*read)(void *priv, uint8_t *buf, size_t len);        //!< 读数据
    int (*ioctl)(void *priv, int cmd, void *arg);             //!< 控制命令
} chardev_ops_t;

/**
 * @brief 字符设备
 */
typedef struct chardev
{
    slist_head_t node;     //!< 全局设备链表节点
    const char *name;      //!< 设备名称
    void *priv;            //!< 私有数据（如 USART_TypeDef*）
    const chardev_ops_t *ops; //!< 操作接口
    spinlock_t lock;       //!< 设备锁
} chardev_t;

/**
 * @brief 注册字符设备
 *
 * @param dev 设备指针
 * @return int 0成功，负值失败
 */
int chardev_register(chardev_t *dev);

/**
 * @brief 按名称查找字符设备
 *
 * @param name 设备名称
 * @return chardev_t* 找到返回设备指针，否则返回NULL
 */
chardev_t *chardev_find(const char *name);

/**
 * @brief 向字符设备写数据
 *
 * @param dev 设备指针
 * @param buf 数据缓冲区
 * @param len 数据长度
 * @return int 实际写入字节数，负值表示错误
 */
int chardev_write(chardev_t *dev, const uint8_t *buf, size_t len);

/**
 * @brief 从字符设备读数据
 *
 * @param dev 设备指针
 * @param buf 数据缓冲区
 * @param len 期望读取长度
 * @return int 实际读取字节数，负值表示错误
 */
int chardev_read(chardev_t *dev, uint8_t *buf, size_t len);

/**
 * @brief 字符设备 IO 控制
 *
 * @param dev 设备指针
 * @param cmd 命令
 * @param arg 参数
 * @return int 0成功，负值失败
 */
int chardev_ioctl(chardev_t *dev, int cmd, void *arg);

/**
 * @brief 获取第一个字符设备（用于遍历）
 *
 * @return chardev_t* 第一个设备，列表为空返回 NULL
 */
chardev_t *chardev_first(void);

/**
 * @brief 获取下一个字符设备（用于遍历）
 *
 * @param dev 当前设备
 * @return chardev_t* 下一个设备，到达末尾返回 NULL
 */
chardev_t *chardev_next(chardev_t *dev);
