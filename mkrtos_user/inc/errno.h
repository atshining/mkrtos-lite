/**
 * @file errno.h
 * @brief 用户态错误码定义与 errno 变量声明
 *
 * 错误码值与内核 mkrtos_knl/inc/knl/err.h 完全一致。
 * 当前使用全局变量，未来可改为每线程存储。
 * 提供 POSIX 标准 errno 宏和 __errno_location() 兼容接口.
 */

#pragma once

#include <err.h>

/* errno — 兼容 POSIX 标准的线程局部错误码 */
extern int _mk_errno;

#ifdef __cplusplus
extern "C" {
#endif

int *__errno_location(void);

#ifdef __cplusplus
}
#endif

#define errno (*__errno_location())
