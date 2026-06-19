/**
 * @file signal.h
 * @brief 信号处理桩 (嵌入式环境无 POSIX 信号)
 *
 * musl strsignal.c 需要信号号定义.
 * 提供基本信号常量桩.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define SIGINT   2
#define SIGILL   4
#define SIGABRT  6
#define SIGFPE   8
#define SIGSEGV  11
#define SIGTERM  15
#define SIGKILL  9
#define SIGSTOP  17

#ifdef __cplusplus
}
#endif
