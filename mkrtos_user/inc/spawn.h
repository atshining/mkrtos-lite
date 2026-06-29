/**
 * @file spawn.h
 * @brief POSIX posix_spawn / posix_spawnp 接口 —— 嵌入式精简实现
 *
 * 提供标准 POSIX 进程创建接口，通过新增系统调用 SYSCALL_POSIX_SPAWN
 * 在内核中加载并启动 AppFS 中的应用。
 *
 * 限制:
 *  - envp 忽略（嵌入式无环境变量）
 *  - attrp 仅定义类型，实际被内核忽略
 *  - posix_spawnp 行为等同 posix_spawn（无 PATH 搜索）
 *  - 最多 8 个 file_actions
 */

#pragma once

#include <syscall.h>
#include <errno.h>
#include <stddef.h>

/* ================================================================
 * 基础类型
 * ================================================================ */

#ifndef pid_t
typedef int pid_t;
#define pid_t pid_t
#endif

/* ================================================================
 * spawn 属性类型 — 与内核 mk_spawn_attr_t 二进制兼容
 * ================================================================ */

typedef struct {
    short flags;
    short reserved;
} posix_spawnattr_t;

#define POSIX_SPAWN_RESETIDS    0x01
#define POSIX_SPAWN_SETPGROUP   0x02
#define POSIX_SPAWN_SETSIGDEF   0x04
#define POSIX_SPAWN_SETSIGMASK  0x08

/* ================================================================
 * 文件操作类型 — 与内核 mk_spawn_faction_t / mk_spawn_factions_t 二进制兼容
 * ================================================================ */

#define POSIX_SPAWN_FCNTL_OPEN   0
#define POSIX_SPAWN_FCNTL_CLOSE  1
#define POSIX_SPAWN_FCNTL_DUP2   2

typedef struct {
    int type;
    union {
        struct { int fildes; const char *path; int oflag; unsigned int mode; } open_act;
        struct { int fildes; } close_act;
        struct { int fildes; int newfildes; } dup2_act;
    };
} posix_spawn_file_action_t;

#define POSIX_SPAWN_FILE_ACTIONS_MAX 8

typedef struct {
    int count;
    posix_spawn_file_action_t actions[POSIX_SPAWN_FILE_ACTIONS_MAX];
} posix_spawn_file_actions_t;

/* ================================================================
 * 文件操作管理（纯用户态）
 * ================================================================ */

static inline int posix_spawn_file_actions_init(
    posix_spawn_file_actions_t *file_actions)
{
    if (!file_actions) { errno = EINVAL; return -1; }
    file_actions->count = 0;
    return 0;
}

static inline int posix_spawn_file_actions_destroy(
    posix_spawn_file_actions_t *file_actions)
{
    if (!file_actions) { errno = EINVAL; return -1; }
    file_actions->count = 0;
    return 0;
}

static inline int posix_spawn_file_actions_addopen(
    posix_spawn_file_actions_t *file_actions,
    int fildes, const char *path, int oflag, unsigned int mode)
{
    if (!file_actions || !path) { errno = EINVAL; return -1; }
    if (file_actions->count >= POSIX_SPAWN_FILE_ACTIONS_MAX)
                                { errno = ENOMEM; return -1; }
    posix_spawn_file_action_t *a = &file_actions->actions[file_actions->count++];
    a->type = POSIX_SPAWN_FCNTL_OPEN;
    a->open_act.fildes = fildes;
    a->open_act.path   = path;
    a->open_act.oflag  = oflag;
    a->open_act.mode   = mode;
    return 0;
}

static inline int posix_spawn_file_actions_addclose(
    posix_spawn_file_actions_t *file_actions, int fildes)
{
    if (!file_actions) { errno = EINVAL; return -1; }
    if (file_actions->count >= POSIX_SPAWN_FILE_ACTIONS_MAX)
                                { errno = ENOMEM; return -1; }
    posix_spawn_file_action_t *a = &file_actions->actions[file_actions->count++];
    a->type = POSIX_SPAWN_FCNTL_CLOSE;
    a->close_act.fildes = fildes;
    return 0;
}

static inline int posix_spawn_file_actions_adddup2(
    posix_spawn_file_actions_t *file_actions, int fildes, int newfildes)
{
    if (!file_actions) { errno = EINVAL; return -1; }
    if (file_actions->count >= POSIX_SPAWN_FILE_ACTIONS_MAX)
                                { errno = ENOMEM; return -1; }
    posix_spawn_file_action_t *a = &file_actions->actions[file_actions->count++];
    a->type = POSIX_SPAWN_FCNTL_DUP2;
    a->dup2_act.fildes    = fildes;
    a->dup2_act.newfildes = newfildes;
    return 0;
}

/* ================================================================
 * spawn 属性管理
 * ================================================================ */

static inline int posix_spawnattr_init(posix_spawnattr_t *attr)
{
    if (!attr) { errno = EINVAL; return -1; }
    attr->flags    = 0;
    attr->reserved = 0;
    return 0;
}

static inline int posix_spawnattr_destroy(posix_spawnattr_t *attr)
{
    if (!attr) { errno = EINVAL; return -1; }
    attr->flags    = 0;
    attr->reserved = 0;
    return 0;
}

/* ================================================================
 * 核心 spawn 接口
 *
 * 内核约定: 返回负值 = 错误码, 正数 = 子进程 PID
 * 用户态约定: 返回 0 成功 (PID 通过 *pid 输出), -1 失败并设置 errno
 * ================================================================ */

/**
 * @brief 在子任务中启动新程序
 *
 * @param pid           输出: 子进程 PID（可为 NULL，不输出 PID）
 * @param path          应用名称（对应 /app/<path>）
 * @param file_actions  可为 NULL
 * @param attrp         可为 NULL（嵌入式忽略）
 * @param argv          NULL 终止的参数数组，argv[0] 为程序名
 * @param envp          可为 NULL（嵌入式忽略）
 * @return 0 成功，-1 失败并设置 errno
 */
static inline int posix_spawn(pid_t *pid, const char *path,
    const posix_spawn_file_actions_t *file_actions,
    const posix_spawnattr_t *attrp,
    char *const argv[], char *const envp[])
{
    (void)envp;
    long r = __syscall4(SYS_posix_spawn,
                        (long)path, (long)argv,
                        (long)file_actions, (long)attrp);
    if (r < 0) { errno = (int)(-r); return -1; }
    if (pid) *pid = (pid_t)r;
    return 0;
}

/**
 * @brief 搜索 PATH 后 spawn —— 嵌入式等同 posix_spawn
 *
 * 嵌入式系统无 PATH 环境变量，行为与 posix_spawn() 完全一致。
 */
static inline int posix_spawnp(pid_t *pid, const char *file,
    const posix_spawn_file_actions_t *file_actions,
    const posix_spawnattr_t *attrp,
    char *const argv[], char *const envp[])
{
    return posix_spawn(pid, file, file_actions, attrp, argv, envp);
}
