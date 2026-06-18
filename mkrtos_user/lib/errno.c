/**
 * @file errno.c
 * @brief 用户态 errno 全局变量定义
 *
 * TODO: 未来多线程支持时改为任务控制块中的 per-thread 存储
 */

#include <errno.h>

int _mk_errno;
