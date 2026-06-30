#pragma once

#include <types.h>

/**
 * @brief 用户空间访问类型
 *
 * VERIFY_READ  — 允许读取：包括 task 的 RAM 区域和 FLASH (text) 区域
 * VERIFY_WRITE — 允许写入：仅限 task 的 RAM 区域
 */
#define VERIFY_READ  0
#define VERIFY_WRITE 1

/**
 * @brief 验证用户空间地址范围的合法性
 *
 * 在当前 task 上下文中检查 [addr, addr+size) 是否属于该 task
 * 的合法内存范围：
 *  - VERIFY_WRITE: 必须在 usp_ram 范围内
 *  - VERIFY_READ:  usp_ram 或 text (FLASH) 范围均可
 *
 * @param type  VERIFY_READ 或 VERIFY_WRITE
 * @param addr  用户空间起始地址
 * @param size  访问字节数（0 表示始终合法）
 * @return 0 表示合法，-EFAULT 表示非法地址
 */
int mk_access_ok(int type, const void *addr, size_t size);

/**
 * @brief 校验用户空间字符串并获取其长度
 *
 * 逐字节校验可读性并扫描 '\\0' 终止符。
 * 不在开头做全量范围校验，避免 addr+maxlen 刚好超出用户 RAM 边界
 * 而实际字符串在边界内已终止时被误拒。
 *
 * 要求字符串必须在 maxlen 范围内以 '\\0' 结尾，否则返回 -EFAULT。
 *
 * @param addr   用户空间字符串指针
 * @param maxlen 最大期望长度（含终止符），通常为 PATH_MAX 等常量
 * @return >=0 字符串长度（不含终止符），-EFAULT 非法地址或未终止
 */
long mk_access_str_ok(const char *addr, long maxlen);
