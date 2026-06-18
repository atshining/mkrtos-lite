/**
 * @file errno.h
 * @brief 用户态错误码定义与 errno 变量声明
 *
 * 错误码值与内核 mkrtos_knl/inc/knl/err.h 完全一致。
 * 当前使用全局变量，未来可改为每线程存储。
 */

#pragma once

/* ================================================================
 * POSIX 错误码 (精简子集)
 * ================================================================ */

#define EPERM           1   /* 操作不允许 */
#define ENOENT          2   /* 文件或目录不存在 */
#define EIO             5   /* I/O 错误 */
#define ENXIO           6   /* 设备不存在 */
#define EBADF           9   /* 无效文件描述符 */
#define ENOMEM         12   /* 内存不足 */
#define EACCES         13   /* 权限不足 */
#define EBUSY          16   /* 设备或资源忙 */
#define EEXIST         17   /* 文件已存在 */
#define ENODEV         19   /* 设备不存在 */
#define ENOTDIR        20   /* 不是目录 */
#define EISDIR         21   /* 是目录 */
#define EINVAL         22   /* 无效参数 */
#define ENFILE         23   /* 文件表溢出 */
#define EMFILE         24   /* 打开文件过多 */
#define ENOSPC         28   /* 设备空间不足 */
#define ESPIPE         29   /* 非法定位 */
#define EROFS          30   /* 只读文件系统 */
#define ENAMETOOLONG   36   /* 文件名过长 */
#define ENOSYS         38   /* 功能未实现 */
#define ENOTEMPTY      39   /* 目录非空 */

/* errno — 线程局部错误码变量 */
extern int _mk_errno;
#define errno _mk_errno
