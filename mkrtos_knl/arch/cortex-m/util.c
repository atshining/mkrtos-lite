/**
 * @file util.c
 * @author ATShining (1358745329@qq.com)
 * @brief
 * @version 0.1
 * @date 2023-09-29
 *
 * @copyright Copyright (c) 2023
 *
 */
#include <types.h>

/**
 * @brief 获取 x 的最高有效位（MSB）位置
 *
 * @note 函数名为 ffs 但实际上返回的是最高有效位（fls 语义），
 *       不是传统 Unix ffs 的最低有效位。
 *       对于 2 的幂次: 返回 log2(x)。例如 ffs(4096) = 12。
 *       对于非 2 的幂次: 返回最高置位的位置。例如 ffs(10) = 3。
 * @warning 仅当 x 为 2 的幂次时，ffs(x)-1 才是正确的 ARM MPU SIZE 编码。
 *
 * @param x 需要获取最高有效位的数
 * @return int 最高有效位的位置（0-based）
 */
int ffs(int x)
{
    int ret;

    __asm__ volatile("clz\t%0, %1"
                     : "=r"(ret)
                     : "r"(x)
                     : "cc");
    ret = (WORD_BITS - 1) - ret;
    return ret;
}
/**
 * @brief 获取x的前导零的个数
 *
 * @param x 需要获取前导零的个数的数
 * @return int 前导零的个数
 */
int clz(umword_t x)
{
    int ret;

    __asm__ volatile("clz\t%0, %1"
                     : "=r"(ret)
                     : "r"(x)
                     : "cc");
    return ret;
}