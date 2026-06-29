/*
 * @Author: ATShining 1358745329@qq.com
 * @Date: 2023-08-14 09:47:54
 * @LastEditors: ATShining 1358745329@qq.com
 * @LastEditTime: 2023-08-14 13:19:14
 * @FilePath: /mkrtos-real/mkrtos_knl/inc/lib/assert.h
 * @Description: 这是默认设置,请设置`customMade`, 打开koroFileHeader查看配置 进行设置: https://github.com/OBKoro1/koro1FileHeader/wiki/%E9%85%8D%E7%BD%AE
 */
#pragma once

#include "printk.h"

extern void mk_kmem_trace(void);
#define assert(cond)                                           \
    do                                                         \
    {                                                          \
        if (!(cond))                                           \
        {                                                      \
            mk_printk("\n%s:%d %s\n", __FILE__, __LINE__, #cond); \
            dumpstack();                                       \
            mk_kmem_trace();                                      \
            /* mk_sys_reset();   */                               \
            while (1)                                          \
                ;                                              \
        }                                                      \
    } while (0)
