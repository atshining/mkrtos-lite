
#pragma once
#include "types.h"

/* ================================================================
 * mk_app_info_t — 应用程序二进制头部（由链接器脚本生成）
 * ================================================================ */

typedef struct mk_app_info
{
    const char d[32];
    const char magic[8];
    union
    {
        struct exec_head_info
        {
            umword_t ram_size;
            umword_t heap_offset;
            umword_t stack_offset;
            umword_t heap_size;
            umword_t stack_size;
            umword_t data_offset;
            umword_t bss_offset;
            umword_t got_start;
            umword_t got_end;
            umword_t rel_start;
            umword_t rel_end;
            umword_t text_start;
            umword_t data_start;
        } i;
        // const char d1[128];
    };
    const char dot_text[];
} mk_app_info_t;

mk_app_info_t *app_info_get(void *addr);
int mk_app_lunch(const char *name, int argc, char *argv[]);

/* ================================================================
 * posix_spawn 内核端类型 — 与用户态 spawn.h 二进制兼容
 * ================================================================ */

#define MK_SPAWN_FILE_ACTIONS_MAX 8

#define MK_SPAWN_ACTION_OPEN   0
#define MK_SPAWN_ACTION_CLOSE  1
#define MK_SPAWN_ACTION_DUP2   2

typedef struct {
    int type;
    union {
        struct { int fildes; const char *path; int oflag; unsigned int mode; } open_act;
        struct { int fildes; } close_act;
        struct { int fildes; int newfildes; } dup2_act;
    };
} mk_spawn_faction_t;

typedef struct {
    int count;
    mk_spawn_faction_t actions[MK_SPAWN_FILE_ACTIONS_MAX];
} mk_spawn_factions_t;

typedef struct {
    short flags;
    short reserved;
} mk_spawn_attr_t;

/**
 * @brief 扩展版应用启动：支持 posix_spawn 文件操作和 PID 输出
 *
 * @param name           应用名称（对应 /app/<name>）
 * @param argc           参数个数
 * @param argv           参数向量（内核空间）
 * @param file_actions   可为 NULL；若非 NULL，则在子线程启动前按序应用
 * @param out_pid        可为 NULL；若非 NULL，则写入子进程 PID
 * @return 0 成功，负值错误码
 */
int mk_app_lunch_ext(const char *name, int argc, char *argv[],
                     const mk_spawn_factions_t *file_actions,
                     pid_t *out_pid);