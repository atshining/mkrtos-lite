/**
 * @file libc.c
 * @brief 全局 libc 结构实例
 *
 * PAGE_SIZE 在嵌入式 MPU 环境中设为 256 (sub-region 最小粒度),
 * 或可使用 MPU region 大小 (通常 256B).
 */

#include "libc.h"

hidden struct __libc __libc = {
    .can_do_threads = 0,
    .threaded = 0,
    .secure = 0,
    .need_locks = 0,
    .threads_minus_1 = 0,
    .page_size = 256,
};
