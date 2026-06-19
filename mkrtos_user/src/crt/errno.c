/**
 * @file errno.c
 * @brief 用户态 errno 全局变量定义
 *
 * 提供 POSIX 兼容的 errno 实现:
 *   errno 宏 -> (*__errno_location())
 *   当前指向全局 _mk_errno, 未来可改为 per-thread 存储.
 */

#include <errno.h>

int _mk_errno;

int *__errno_location(void)
{
    return &_mk_errno;
}
