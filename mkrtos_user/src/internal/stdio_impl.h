/**
 * @file stdio_impl.h
 * @brief stdio 内部桩定义
 *
 * 当前不移植 stdio, 仅提供最小化类型定义,
 * 供可能引用 FILE 类型的其他模块 (如 strtol) 使用.
 */

#pragma once

#include <features.h>
#include <stddef.h>

/* 最小化 FILE 结构 (实际未使用, 仅满足类型引用) */
typedef struct _IO_FILE FILE;

extern hidden FILE *const __stdin_used;
extern hidden FILE *const __stdout_used;
extern hidden FILE *const __stderr_used;
