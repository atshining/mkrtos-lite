/**
 * @file shm.h
 * @brief 用户态 POSIX 共享内存接口
 *
 * 提供 shm_open / shm_unlink / shm_getptr / shm_getsize。
 * 所有 task 共享同一块预分配内存池，shm_open 从池中分配并返回 handle。
 */

#pragma once

#include <syscall.h>
#include <errno.h>
#include <stddef.h>

/**
 * @brief 创建或打开命名共享内存
 *
 * 若 name 已存在：打开已有对象（size 参数忽略），返回 handle。
 * 若 name 不存在：创建新的共享内存对象。
 *
 * @param name  共享内存名称
 * @param size  创建时的请求大小（字节）
 * @return >=0 handle，-1 错误（errno 设置）
 */
static inline int shm_open(const char *name, size_t size)
{
    long r = __syscall(SYS_shm_open, (long)name, (long)size, 0);
    if (r < 0)
    {
        errno = (int)(-r);
        return -1;
    }
    return (int)r;
}

/**
 * @brief 移除共享内存的名称绑定
 *
 * 取消名称注册。对象在最后一个 handle 关闭时自动释放。
 *
 * @param name  共享内存名称
 * @return 0 成功，-1 错误（errno 设置）
 */
static inline int shm_unlink(const char *name)
{
    long r = __syscall(SYS_shm_unlink, (long)name, 0, 0);
    if (r < 0)
    {
        errno = (int)(-r);
        return -1;
    }
    return 0;
}

/**
 * @brief 获取共享内存的数据指针
 *
 * 返回的指针在 task 地址空间中可直接读写（已通过 MPU 保护）。
 *
 * @param handle  shm_open 返回的 handle
 * @return 数据指针，NULL 错误（errno 设置）
 */
static inline void *shm_getptr(int handle)
{
    long r = __syscall(SYS_shm_getptr, (long)handle, 0, 0);
    if (r < 0)
    {
        errno = (int)(-r);
        return NULL;
    }
    return (void *)r;
}

/**
 * @brief 获取共享内存的实际大小
 *
 * @param handle  shm_open 返回的 handle
 * @return 实际大小（字节），0 错误（errno 设置）
 */
static inline size_t shm_getsize(int handle)
{
    long r = __syscall(SYS_shm_getsize, (long)handle, 0, 0);
    if (r < 0)
    {
        errno = (int)(-r);
        return 0;
    }
    return (size_t)r;
}
