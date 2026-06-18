/**
 * @file appfs_pack.h
 * @brief AppFS 镜像打包工具 — 数据结构定义
 *
 * 与内核 appfs.h 保持结构体布局一致，确保生成的镜像能被内核正确识别。
 * 这是一个独立的宿主机工具，无内核依赖。
 */

#ifndef APPFS_PACK_H
#define APPFS_PACK_H

#include <stdint.h>
#include <stdio.h>

/* ================================================================
 * 常量定义（与内核 appfs.h 保持一致）
 * ================================================================ */

#define APPFS_MAGIC          "APPFS"
#define APPFS_VERSION        2
#define APPFS_FILE_NAME_MAX  52

/* ================================================================
 * 工具宏
 * ================================================================ */

#define ROUND_UP(a, b)   (((a) / (b)) + (((a) % (b)) ? 1 : 0))
#define ROUND_DOWN(a, b) ((a) / (b))
#define MIN(a, b)        ((a) < (b) ? (a) : (b))
#define MAX(a, b)        ((a) > (b) ? (a) : (b))

#define BITS_PER_BYTE       8
#define BYTE_PER_PTR        ((int)sizeof(uint32_t))
#define BITS_PER_PTR        (BYTE_PER_PTR * BITS_PER_BYTE)

/* ================================================================
 * 磁盘数据结构（与内核 layout 完全一致）
 * ================================================================ */

/**
 * @brief 超级块 — 存储文件系统布局信息
 *
 * 位于 Block 0，内核通过 fs_info_save_t 解析镜像布局。
 */
typedef struct {
    char magic[8];         /**< 魔数 "APPFS" */
    int  version;          /**< 版本号，当前为 2 */
    int  blockinfo_inx;    /**< 块位图起始块号 */
    int  blockinfo_nr;     /**< 块位图占用块数 */
    int  dirinfo_inx;      /**< 目录信息起始块号 */
    int  dirinfo_nr;       /**< 目录信息占用块数 */
    int  backup_inx;       /**< 备份块号（dirinfo 原子写保护） */
    int  block_inx;        /**< 数据区起始块号 */
    int  block_nr;         /**< 闪存总块数 */
    int  block_size;       /**< 单块字节数 */
} fs_info_save_t;

/**
 * @brief 目录项 — 描述一个文件
 *
 * 每个条目 64 字节，存放在 dirinfo 区域。
 * 注意：PACKED 可能导致 sizeof(dir_info_t) 与内核不一致，
 * 此处不加 PACKED，由编译器和内核共同保证一致性（均为自然对齐）。
 */
typedef struct {
    char name[APPFS_FILE_NAME_MAX];  /**< 文件名（'\0' 结尾） */
    int  block_inx;                  /**< 文件数据起始块号 */
    int  size;                       /**< 文件大小（字节） */
    int  ref;                        /**< 引用计数（镜像中固定为 0） */
} dir_info_t;

/* ================================================================
 * 文件列表（内存中的临时结构）
 * ================================================================ */

/**
 * @brief 文件条目 — 记录一个待打包文件的信息
 */
typedef struct {
    char *name;          /**< 文件名（动态分配） */
    char *path;          /**< 完整路径（动态分配） */
    int   size;          /**< 文件大小（字节） */
} file_entry_t;

/**
 * @brief 文件列表
 */
typedef struct {
    file_entry_t *entries;  /**< 文件条目数组 */
    int           count;     /**< 文件数量 */
    int           capacity;  /**< 数组容量 */
} file_list_t;

/* ================================================================
 * 函数声明
 * ================================================================ */

/**
 * @brief 扫描目录，收集所有普通文件
 * @param dir_path  目录路径
 * @param list      输出文件列表
 * @return 0 成功，-1 失败
 */
int scan_directory(const char *dir_path, file_list_t *list);

/**
 * @brief 释放文件列表内存
 */
void file_list_free(file_list_t *list);

/**
 * @brief 生成 appfs 镜像
 * @param list       文件列表
 * @param block_size 块大小
 * @param block_nr   总块数（0 表示自动计算）
 * @param out_path   输出镜像路径
 * @param force      是否强制覆盖
 * @return 0 成功，-1 失败
 */
int generate_image(const file_list_t *list, int block_size, int block_nr,
                   const char *out_path);

/**
 * @brief 从 appfs 镜像中解包所有文件
 * @param img_path   镜像文件路径
 * @param out_dir    输出目录（会被创建如果不存在）
 * @return >=0 成功解包的文件数，-1 失败
 */
int unpack_image(const char *img_path, const char *out_dir);

#endif /* APPFS_PACK_H */
