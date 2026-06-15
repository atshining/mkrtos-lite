/**
 * @file fcntl.h
 * @author ATShining (1358745329@qq.com)
 * @brief 文件控制接口 - 打开标志定义
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

/* 访问模式 */
#define O_RDONLY    00000000  /* 只读 */
#define O_WRONLY    00000001  /* 只写 */
#define O_RDWR      00000002  /* 读写 */
#define O_ACCMODE   00000003  /* 访问模式掩码 */

/* 创建标志 */
#define O_CREAT     00000100  /* 如果文件不存在则创建 */
#define O_EXCL      00000200  /* 与 O_CREAT 一起使用，文件存在则失败 */
#define O_TRUNC     00001000  /* 打开时截断文件 */
#define O_APPEND    00002000  /* 追加模式 */
#define O_DIRECTORY 00200000  /* 必须是目录 */

/* 状态标志 */
#define O_NONBLOCK  04000     /* 非阻塞模式 */
#define O_NDELAY    O_NONBLOCK
