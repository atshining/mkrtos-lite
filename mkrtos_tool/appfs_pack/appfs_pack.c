/**
 * @file appfs_pack.c
 * @brief AppFS 镜像打包工具 — 将目录下的文件打包为 appfs 格式镜像
 *
 * 使用方式:
 *   Pack:   appfs_pack -i <input_dir> -o <output_img> [-b block_size] [-n block_count] [-f]
 *   Unpack: appfs_pack -x <input_img> -o <output_dir> [-f]
 *
 * 生成的镜像可直接烧录到 flash，被内核 appfs 模块识别和挂载。
 */

#include "appfs_pack.h"

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ================================================================
 * 文件列表操作
 * ================================================================ */

#define FILE_LIST_INIT_CAP 16

static int file_entry_cmp(const void *a, const void *b)
{
    const file_entry_t *ea = (const file_entry_t *)a;
    const file_entry_t *eb = (const file_entry_t *)b;
    return strcmp(ea->name, eb->name);
}

int scan_directory(const char *dir_path, file_list_t *list)
{
    DIR *dir;
    struct dirent *ent;
    struct stat st;
    int ret;

    dir = opendir(dir_path);
    if (!dir) {
        fprintf(stderr, "Error: cannot open directory '%s': %s\n",
                dir_path, strerror(errno));
        return -1;
    }

    memset(list, 0, sizeof(*list));
    list->capacity = FILE_LIST_INIT_CAP;
    list->entries = calloc((size_t)list->capacity, sizeof(file_entry_t));
    if (!list->entries) {
        fprintf(stderr, "Error: out of memory\n");
        closedir(dir);
        return -1;
    }

    while ((ent = readdir(dir)) != NULL) {
        /* 跳过 . 和 .. */
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;

        /* 构建完整路径 */
        size_t path_len = strlen(dir_path) + 1 + strlen(ent->d_name) + 1;
        char *full_path = malloc(path_len);
        if (!full_path) {
            fprintf(stderr, "Error: out of memory\n");
            goto fail;
        }
        snprintf(full_path, path_len, "%s/%s", dir_path, ent->d_name);

        ret = stat(full_path, &st);
        if (ret < 0) {
            fprintf(stderr, "Warning: cannot stat '%s': %s, skipping\n",
                    full_path, strerror(errno));
            free(full_path);
            continue;
        }

        /* 只处理普通文件 */
        if (!S_ISREG(st.st_mode)) {
            fprintf(stderr, "Warning: '%s' is not a regular file, skipping\n",
                    full_path);
            free(full_path);
            continue;
        }

        /* 校验文件名长度 */
        if (strlen(ent->d_name) >= APPFS_FILE_NAME_MAX) {
            fprintf(stderr, "Error: filename '%s' too long (max %d chars), skipping\n",
                    ent->d_name, APPFS_FILE_NAME_MAX - 1);
            free(full_path);
            continue;
        }

        /* 检查文件名是否包含 '/'（子目录路径） */
        if (strchr(ent->d_name, '/') != NULL) {
            fprintf(stderr, "Warning: '%s' contains path separator, skipping\n",
                    ent->d_name);
            free(full_path);
            continue;
        }

        /* 检查重名 */
        for (int i = 0; i < list->count; i++) {
            if (strcmp(list->entries[i].name, ent->d_name) == 0) {
                fprintf(stderr, "Warning: duplicate filename '%s', skipping\n",
                        ent->d_name);
                free(full_path);
                goto next_entry;
            }
        }

        /* 扩容 */
        if (list->count >= list->capacity) {
            int new_cap = list->capacity * 2;
            file_entry_t *new_entries = realloc(list->entries,
                                                (size_t)new_cap * sizeof(file_entry_t));
            if (!new_entries) {
                fprintf(stderr, "Error: out of memory\n");
                free(full_path);
                goto fail;
            }
            list->entries = new_entries;
            list->capacity = new_cap;
        }

        /* 添加条目 */
        file_entry_t *entry = &list->entries[list->count];
        entry->name = strdup(ent->d_name);
        if (!entry->name) {
            fprintf(stderr, "Error: out of memory\n");
            free(full_path);
            goto fail;
        }
        entry->path = full_path;
        entry->size = (int)st.st_size;
        list->count++;

        continue;

    next_entry:
        /* 跳过重复文件名 — 已经在上面 free(full_path) 了 */
        ;
    }

    closedir(dir);

    /* 按文件名排序（保证确定性） */
    if (list->count > 0)
        qsort(list->entries, (size_t)list->count, sizeof(file_entry_t),
              file_entry_cmp);

    return 0;

fail:
    closedir(dir);
    file_list_free(list);
    return -1;
}

void file_list_free(file_list_t *list)
{
    if (!list) return;
    for (int i = 0; i < list->count; i++) {
        free(list->entries[i].name);
        free(list->entries[i].path);
    }
    free(list->entries);
    memset(list, 0, sizeof(*list));
}

/* ================================================================
 * 位图辅助
 * ================================================================ */

/**
 * @brief 在位图块中标记一个块范围
 * @param bitmap     位图数据缓冲区
 * @param block_size 块大小
 * @param st         起始块号（含）
 * @param end        结束块号（含）
 * @param is_free    1=标记为空闲(1), 0=标记为已用(0)
 */
static void bitmap_mark_range(uint8_t *bitmap, int block_size,
                              int st, int end, int is_free)
{
    int bits_per_block = block_size * BITS_PER_BYTE;

    for (int i = st; i <= end; i++) {
        int blk_inx    = i / bits_per_block;
        int bit_offset = i % bits_per_block;
        int word_inx   = bit_offset / BITS_PER_PTR;
        int bit_inx    = bit_offset % BITS_PER_PTR;

        uint32_t *word = (uint32_t *)(bitmap + (size_t)blk_inx * block_size) + word_inx;

        if (is_free)
            *word |= (1UL << bit_inx);
        else
            *word &= ~(1UL << bit_inx);
    }
}

/* ================================================================
 * 镜像生成
 * ================================================================ */

int generate_image(const file_list_t *list, int block_size, int block_nr,
                   const char *out_path)
{
    int ret = -1;
    FILE *fp = NULL;
    uint8_t *buf = NULL;       /* 通用块缓冲区 */
    uint8_t *bitmap = NULL;    /* 位图区 */
    int file_count = list->count;
    int auto_mode = (block_nr <= 0);  /* 是否自动计算块数 */

    /* 计算目录信息块数 */
    int dirinfo_nr = ROUND_UP(file_count * (int)sizeof(dir_info_t), block_size);

    /* 计算数据块需求 */
    int data_blocks = 0;
    for (int i = 0; i < file_count; i++) {
        if (list->entries[i].size > 0)
            data_blocks += ROUND_UP(list->entries[i].size, block_size);
    }

    /*
     * 迭代确定 block_nr 和 blockinfo_nr（二者互依赖）：
     *   block_nr = blockinfo_inx + blockinfo_nr + dirinfo_nr + 1 + data_blocks
     *   blockinfo_nr = ROUND_UP(block_nr, block_size * 8)
     */
    int blockinfo_nr = 1;

    if (auto_mode) {
        /* 自动模式：迭代收敛 */
        int prev_blockinfo_nr;
        do {
            prev_blockinfo_nr = blockinfo_nr;
            int meta_blocks = 1 /* super */ + blockinfo_nr + dirinfo_nr + 1 /* backup */;
            block_nr = meta_blocks + data_blocks;
            blockinfo_nr = ROUND_UP(block_nr, block_size * BITS_PER_BYTE);
        } while (blockinfo_nr != prev_blockinfo_nr);

        printf("Auto-calculated block_nr = %d\n", block_nr);
    } else {
        /* 手动模式：仅根据用户指定的 block_nr 计算 blockinfo_nr */
        blockinfo_nr = ROUND_UP(block_nr, block_size * BITS_PER_BYTE);

        /* 验证最小容量 */
        int meta_blocks = 1 /* super */ + blockinfo_nr + dirinfo_nr + 1 /* backup */;
        int min_blocks = meta_blocks + data_blocks;
        if (block_nr < min_blocks) {
            fprintf(stderr, "Error: block_nr %d too small, need at least %d blocks "
                    "(%d metadata + %d data)\n",
                    block_nr, min_blocks, meta_blocks, data_blocks);
            return -1;
        }
    }

    /* 最终布局 */
    int blockinfo_inx = 1;
    int dirinfo_inx   = blockinfo_inx + blockinfo_nr;
    int backup_inx    = dirinfo_inx + dirinfo_nr;
    int data_start    = backup_inx + 1;

    /* 校验：确保 backup_inx 在有效块内 */
    if (backup_inx >= block_nr) {
        fprintf(stderr, "Error: backup block %d exceeds total blocks %d\n",
                backup_inx, block_nr);
        return -1;
    }

    printf("AppFS image layout:\n");
    printf("  block_size     = %d\n", block_size);
    printf("  block_nr       = %d\n", block_nr);
    printf("  file_count     = %d\n", file_count);
    printf("  blockinfo:     block %d, %d blocks\n", blockinfo_inx, blockinfo_nr);
    printf("  dirinfo:       block %d, %d blocks\n", dirinfo_inx, dirinfo_nr);
    printf("  backup:        block %d\n", backup_inx);
    if (data_start < block_nr)
        printf("  data area:     block %d ~ %d\n", data_start, block_nr - 1);
    else
        printf("  data area:     (none)\n");
    printf("  image size:    %d bytes (%.2f KB)\n",
           block_nr * block_size, (double)(block_nr * block_size) / 1024.0);

    /* 打开输出文件 */
    fp = fopen(out_path, "wb");
    if (!fp) {
        fprintf(stderr, "Error: cannot create '%s': %s\n",
                out_path, strerror(errno));
        return -1;
    }

    /* 分配缓冲区 */
    buf = calloc((size_t)block_size, 1);
    if (!buf) {
        fprintf(stderr, "Error: out of memory\n");
        goto cleanup;
    }

    /* 分配位图区（全部初始化为 0xFF = 空闲） */
    size_t bitmap_size = (size_t)blockinfo_nr * block_size;
    bitmap = calloc(bitmap_size, 1);
    if (!bitmap) {
        fprintf(stderr, "Error: out of memory\n");
        goto cleanup;
    }
    memset(bitmap, 0xFF, bitmap_size);

    /* ================================================================
     * 写入 Super Block (Block 0)
     * ================================================================ */
    {
        fs_info_save_t *sb = (fs_info_save_t *)buf;
        memset(buf, 0, block_size);
        memcpy(sb->magic, APPFS_MAGIC, sizeof(sb->magic));
        sb->version       = APPFS_VERSION;
        sb->blockinfo_inx = blockinfo_inx;
        sb->blockinfo_nr  = blockinfo_nr;
        sb->dirinfo_inx   = dirinfo_inx;
        sb->dirinfo_nr    = dirinfo_nr;
        sb->backup_inx    = backup_inx;
        sb->block_inx     = data_start;
        sb->block_nr      = block_nr;
        sb->block_size    = block_size;

        if (fwrite(buf, (size_t)block_size, 1, fp) != 1) {
            fprintf(stderr, "Error: write super block failed\n");
            goto cleanup;
        }
    }

    /* ================================================================
     * 计算文件数据块分配 & 构建位图
     * ================================================================ */

    /* 为每个文件分配起始块号，按目录项顺序连续分配 */
    int *file_block_start = calloc((size_t)file_count, sizeof(int));
    if (!file_block_start && file_count > 0) {
        fprintf(stderr, "Error: out of memory\n");
        goto cleanup;
    }

    {
        int cur_block = data_start;
        for (int i = 0; i < file_count; i++) {
            if (list->entries[i].size <= 0) {
                file_block_start[i] = 0;  /* 零大小文件不占块 */
                continue;
            }
            int need_blocks = ROUND_UP(list->entries[i].size, block_size);
            if (cur_block + need_blocks > block_nr) {
                fprintf(stderr, "Error: not enough blocks for '%s'\n",
                        list->entries[i].name);
                free(file_block_start);
                goto cleanup;
            }
            file_block_start[i] = cur_block;
            cur_block += need_blocks;
        }
    }

    /* 标记位图 */
    /* 元数据区域（block 0 ~ backup_inx）标记为已用 */
    bitmap_mark_range(bitmap, block_size, 0, backup_inx, 0);

    /* 文件数据区域标记为已用 */
    for (int i = 0; i < file_count; i++) {
        if (list->entries[i].size <= 0)
            continue;
        int st  = file_block_start[i];
        int end = st + ROUND_UP(list->entries[i].size, block_size) - 1;
        bitmap_mark_range(bitmap, block_size, st, end, 0);
    }

    /* 写入位图区 */
    for (int i = 0; i < blockinfo_nr; i++) {
        if (fwrite(bitmap + (size_t)i * block_size, (size_t)block_size, 1, fp) != 1) {
            fprintf(stderr, "Error: write blockinfo block %d failed\n", i);
            free(file_block_start);
            goto cleanup;
        }
    }

    /* ================================================================
     * 写入 DirInfo 区
     * ================================================================ */
    {
        int entries_per_block = block_size / (int)sizeof(dir_info_t);
        int entries_written = 0;

        for (int blk = 0; blk < dirinfo_nr; blk++) {
            memset(buf, 0, block_size);
            dir_info_t *dirs = (dir_info_t *)buf;

            for (int j = 0; j < entries_per_block && entries_written < file_count; j++) {
                const file_entry_t *fe = &list->entries[entries_written];
                dir_info_t *di = &dirs[j];

                strncpy(di->name, fe->name, APPFS_FILE_NAME_MAX);
                di->name[APPFS_FILE_NAME_MAX - 1] = '\0';
                di->block_inx = file_block_start[entries_written];
                di->size      = fe->size;
                di->ref       = 0;

                entries_written++;
            }

            if (fwrite(buf, (size_t)block_size, 1, fp) != 1) {
                fprintf(stderr, "Error: write dirinfo block %d failed\n", blk);
                free(file_block_start);
                goto cleanup;
            }
        }
    }

    /* ================================================================
     * 写入备份块（全 0xFF = 未使用）
     * ================================================================ */
    {
        memset(buf, 0xFF, block_size);
        if (fwrite(buf, (size_t)block_size, 1, fp) != 1) {
            fprintf(stderr, "Error: write backup block failed\n");
            free(file_block_start);
            goto cleanup;
        }
    }

    /* ================================================================
     * 写入文件数据
     * ================================================================ */

    /* 如果尚未到达数据区起始块，填充 0xFF */
    {
        long cur_pos = ftell(fp);
        long target_pos = (long)data_start * block_size;
        if (cur_pos < target_pos) {
            /* 填充空闲块 */
            memset(buf, 0xFF, block_size);
            long fill_blocks = (target_pos - cur_pos) / block_size;
            for (long i = 0; i < fill_blocks; i++) {
                if (fwrite(buf, (size_t)block_size, 1, fp) != 1) {
                    fprintf(stderr, "Error: write filler block failed\n");
                    free(file_block_start);
                    goto cleanup;
                }
            }
        }
    }

    for (int i = 0; i < file_count; i++) {
        const file_entry_t *fe = &list->entries[i];

        printf("  writing '%s' (%d bytes) at block %d\n",
               fe->name, fe->size, file_block_start[i]);

        if (fe->size <= 0) {
            /* 空文件：不占块 */
            continue;
        }

        /* 打开源文件 */
        FILE *sfp = fopen(fe->path, "rb");
        if (!sfp) {
            fprintf(stderr, "Error: cannot read '%s': %s\n",
                    fe->path, strerror(errno));
            free(file_block_start);
            goto cleanup;
        }

        int remaining = fe->size;
        int data_block = file_block_start[i];

        while (remaining > 0) {
            int chunk = MIN(remaining, block_size);
            memset(buf, 0xFF, block_size);  /* 未写入部分保持 0xFF */

            size_t nread = fread(buf, 1, (size_t)chunk, sfp);
            if ((int)nread != chunk) {
                fprintf(stderr, "Error: short read from '%s' (expected %d, got %zu)\n",
                        fe->path, chunk, nread);
                fclose(sfp);
                free(file_block_start);
                goto cleanup;
            }

            if (fwrite(buf, (size_t)block_size, 1, fp) != 1) {
                fprintf(stderr, "Error: write data block %d failed\n", data_block);
                fclose(sfp);
                free(file_block_start);
                goto cleanup;
            }

            remaining -= chunk;
            data_block++;
        }

        fclose(sfp);
    }

    /* 如果还有剩余块（手动指定 block_nr 大于所需），填充空闲块 */
    {
        long cur_pos = ftell(fp);
        long total_size = (long)block_nr * block_size;
        if (cur_pos < total_size) {
            memset(buf, 0xFF, block_size);
            long remain = total_size - cur_pos;
            while (remain > 0) {
                int chunk = (int)MIN(remain, block_size);
                if (fwrite(buf, (size_t)chunk, 1, fp) != 1) {
                    fprintf(stderr, "Error: write trailing filler failed\n");
                    free(file_block_start);
                    goto cleanup;
                }
                remain -= chunk;
            }
        }
    }

    free(file_block_start);
    ret = 0;

cleanup:
    if (fp) fclose(fp);
    free(buf);
    free(bitmap);

    if (ret == 0)
        printf("Success: image written to '%s' (%d bytes)\n",
               out_path, block_nr * block_size);
    else
        unlink(out_path);  /* 删除不完整的镜像 */

    return ret;
}

/* ================================================================
 * 镜像解包
 * ================================================================ */

int unpack_image(const char *img_path, const char *out_dir)
{
    FILE *fp = NULL;
    uint8_t *dir_buf = NULL;   /* 目录块缓冲区 */
    uint8_t *data_buf = NULL;  /* 数据块缓冲区（独立，避免覆盖 dir_buf） */
    int ret = -1;
    int count = 0;

    fp = fopen(img_path, "rb");
    if (!fp) {
        fprintf(stderr, "Error: cannot open image '%s': %s\n",
                img_path, strerror(errno));
        return -1;
    }

    /* 获取文件大小 */
    fseek(fp, 0, SEEK_END);
    long img_size = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    /* 读取 Super Block */
    fs_info_save_t sb;
    if (fread(&sb, sizeof(sb), 1, fp) != 1) {
        fprintf(stderr, "Error: failed to read super block from '%s'\n", img_path);
        goto cleanup;
    }

    /* 校验魔数 */
    if (memcmp(sb.magic, APPFS_MAGIC, sizeof(sb.magic)) != 0) {
        fprintf(stderr, "Error: invalid magic, expected '%s' got '%8s'\n",
                APPFS_MAGIC, sb.magic);
        goto cleanup;
    }

    /* 校验版本 */
    if (sb.version != APPFS_VERSION) {
        fprintf(stderr, "Error: unsupported version %d (expected %d)\n",
                sb.version, APPFS_VERSION);
        goto cleanup;
    }

    printf("AppFS image info:\n");
    printf("  version        = %d\n", sb.version);
    printf("  block_size     = %d\n", sb.block_size);
    printf("  block_nr       = %d\n", sb.block_nr);
    printf("  blockinfo:     block %d, %d blocks\n", sb.blockinfo_inx, sb.blockinfo_nr);
    printf("  dirinfo:       block %d, %d blocks\n", sb.dirinfo_inx, sb.dirinfo_nr);
    printf("  backup:        block %d\n", sb.backup_inx);
    printf("  data area:     block %d\n", sb.block_inx);
    printf("  image size:    %ld bytes (%.2f KB)\n",
           img_size, (double)img_size / 1024.0);

    /* 分配双缓冲区：dir_buf 存目录项，data_buf 存文件数据 */
    int bs = sb.block_size;
    dir_buf = malloc((size_t)bs);
    data_buf = malloc((size_t)bs);
    if (!dir_buf || !data_buf) {
        fprintf(stderr, "Error: out of memory\n");
        goto cleanup;
    }

    /* 创建输出目录 */
    if (mkdir(out_dir, 0755) < 0 && errno != EEXIST) {
        fprintf(stderr, "Error: cannot create output dir '%s': %s\n",
                out_dir, strerror(errno));
        goto cleanup;
    }

    /* 遍历所有 dirinfo 块 */
    int entries_per_block = bs / (int)sizeof(dir_info_t);

    for (int blk = 0; blk < sb.dirinfo_nr; blk++) {
        /* 定位并读取 dirinfo 块 */
        long offset = (long)(sb.dirinfo_inx + blk) * bs;
        if (fseek(fp, offset, SEEK_SET) < 0) {
            fprintf(stderr, "Error: seek to dirinfo block %d failed\n", blk);
            goto cleanup;
        }
        if (fread(dir_buf, (size_t)bs, 1, fp) != 1) {
            fprintf(stderr, "Error: read dirinfo block %d failed\n", blk);
            goto cleanup;
        }

        dir_info_t *entries = (dir_info_t *)dir_buf;

        for (int j = 0; j < entries_per_block; j++) {
            dir_info_t *di = &entries[j];

            /* 空条目：跳过 */
            if (di->name[0] == '\0')
                continue;

            printf("  extracting '%s' (%d bytes) from block %d\n",
                   di->name, di->size, di->block_inx);

            /* 构建输出路径 */
            size_t out_path_len = strlen(out_dir) + 1 + strlen(di->name) + 1;
            char *out_path = malloc(out_path_len);
            if (!out_path) {
                fprintf(stderr, "Error: out of memory\n");
                goto cleanup;
            }
            snprintf(out_path, out_path_len, "%s/%s", out_dir, di->name);

            FILE *ofp = fopen(out_path, "wb");
            if (!ofp) {
                fprintf(stderr, "Error: cannot create '%s': %s\n",
                        out_path, strerror(errno));
                free(out_path);
                goto cleanup;
            }

            if (di->size > 0) {
                /* 读取文件数据（使用独立 data_buf，避免破坏 dir_buf） */
                int remaining = di->size;
                int cur_block = di->block_inx;

                while (remaining > 0) {
                    int chunk = MIN(remaining, bs);

                    /* 定位并读取数据块 */
                    long data_offset = (long)cur_block * bs;
                    if (fseek(fp, data_offset, SEEK_SET) < 0) {
                        fprintf(stderr, "Error: seek to data block %d failed\n",
                                cur_block);
                        fclose(ofp);
                        free(out_path);
                        goto cleanup;
                    }
                    if (fread(data_buf, (size_t)bs, 1, fp) != 1) {
                        fprintf(stderr, "Error: read data block %d failed\n",
                                cur_block);
                        fclose(ofp);
                        free(out_path);
                        goto cleanup;
                    }

                    if (fwrite(data_buf, (size_t)chunk, 1, ofp) != 1) {
                        fprintf(stderr, "Error: write to '%s' failed\n", out_path);
                        fclose(ofp);
                        free(out_path);
                        goto cleanup;
                    }

                    remaining -= chunk;
                    cur_block++;
                }
            }
            /* else: 零大小文件，创建空文件即可（已由 fopen wb 完成） */

            fclose(ofp);
            free(out_path);
            count++;
        }
    }

    ret = count;

cleanup:
    if (fp) fclose(fp);
    free(dir_buf);
    free(data_buf);

    if (ret >= 0)
        printf("Success: extracted %d file(s) to '%s'\n", ret, out_dir);

    return ret;
}

/* ================================================================
 * 主函数
 * ================================================================ */

static void print_usage(const char *prog)
{
    printf("Usage:\n"
           "  Pack:   %s -i <dir> -o <img> [-b block_size] [-n block_count] [-f]\n"
           "  Unpack: %s -x <img> -o <dir> [-f]\n"
           "\n"
           "Options:\n"
           "  -i <dir>     Input directory containing files to pack\n"
           "  -x <img>     Input image file to unpack\n"
           "  -o <path>    Output: image path (pack) or extract dir (unpack)\n"
           "  -b <size>    Block size in bytes (pack only, default: 4096)\n"
           "  -n <count>   Total block count (pack only, default: auto)\n"
           "  -f           Force overwrite existing output\n"
           "  -h           Show this help message\n"
           "\n"
           "AppFS format version: %d\n"
           "Max filename length:  %d characters\n",
           prog, prog, APPFS_VERSION, APPFS_FILE_NAME_MAX - 1);
}

int main(int argc, char *argv[])
{
    const char *input_dir  = NULL;  /* -i: pack input */
    const char *input_img  = NULL;  /* -x: unpack input */
    const char *output     = NULL;  /* -o: pack output image / unpack output dir */
    int block_size = 4096;
    int block_nr = 0;  /* 0 = auto */
    int force = 0;
    int mode = 0;  /* 0 = none, 1 = pack, 2 = unpack */
    int opt;

    while ((opt = getopt(argc, argv, "i:x:o:b:n:fh")) != -1) {
        switch (opt) {
        case 'i':
            input_dir = optarg;
            mode = 1;
            break;
        case 'x':
            input_img = optarg;
            mode = 2;
            break;
        case 'o':
            output = optarg;
            break;
        case 'b':
            block_size = atoi(optarg);
            if (block_size <= 0 || block_size % sizeof(uint32_t) != 0) {
                fprintf(stderr, "Error: block_size must be a positive multiple of %zu\n",
                        sizeof(uint32_t));
                return 1;
            }
            break;
        case 'n':
            block_nr = atoi(optarg);
            if (block_nr < 0) {
                fprintf(stderr, "Error: block_count must be >= 0\n");
                return 1;
            }
            break;
        case 'f':
            force = 1;
            break;
        case 'h':
            print_usage(argv[0]);
            return 0;
        default:
            print_usage(argv[0]);
            return 1;
        }
    }

    if (!output) {
        fprintf(stderr, "Error: -o is required\n\n");
        print_usage(argv[0]);
        return 1;
    }

    if (mode == 1) {
        /* ======== 打包模式 ======== */

        /* 检查输出文件是否已存在 */
        if (!force) {
            struct stat st;
            if (stat(output, &st) == 0) {
                fprintf(stderr, "Error: output file '%s' already exists. "
                        "Use -f to force overwrite.\n", output);
                return 1;
            }
        }

        /* 扫描目录 */
        file_list_t list;
        if (scan_directory(input_dir, &list) < 0)
            return 1;

        printf("Found %d file(s) in '%s'\n", list.count, input_dir);
        for (int i = 0; i < list.count; i++) {
            printf("  [%d] %s (%d bytes)\n", i, list.entries[i].name, list.entries[i].size);
        }

        int ret = generate_image(&list, block_size, block_nr, output);
        file_list_free(&list);
        return ret == 0 ? 0 : 1;

    } else if (mode == 2) {
        /* ======== 解包模式 ======== */

        /* 检查输出目录（若已存在且非空，提示 -f） */
        if (!force) {
            DIR *d = opendir(output);
            if (d) {
                struct dirent *e = readdir(d);
                closedir(d);
                if (e) {
                    fprintf(stderr, "Error: output directory '%s' is not empty. "
                            "Use -f to force.\n", output);
                    return 1;
                }
            }
        }

        int ret = unpack_image(input_img, output);
        return ret >= 0 ? 0 : 1;
    }

    fprintf(stderr, "Error: specify -i (pack) or -x (unpack)\n\n");
    print_usage(argv[0]);
    return 1;
}
