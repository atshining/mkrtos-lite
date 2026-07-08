/**
 * @file mk_hardgen.h
 * @brief HardTree 生成宏数据库 — 占位模板
 *
 * 此文件在 HTC 编译器运行前作为占位。
 * 构建时 HTC 编译器会在 build/generated/ 目录下生成实际的头文件，
 * 该生成文件会通过 -I 路径优先被包含。
 *
 * @copyright (c) 2026, mkrtos-lite
 * @license SPDX-License-Identifier: Apache-2.0
 */

#ifndef __MK_HARDGEN_H__
#define __MK_HARDGEN_H__

/*
 * 如果看到此注释，说明 HTC 编译器未运行或生成的头文件未被正确包含。
 * 请检查 CMake 构建日志中的 "HTC: Compiling device tree" 步骤。
 *
 * 手动运行: python3 mkrtos_tool/htc_compile.py -i <board>.hts -o <output>
 */

#endif /* __MK_HARDGEN_H__ */
