#include <assert.h>
#include <err.h>
#include <stdint.h>
#include <printk.h>
#include <string.h>
#include "appfs.h"

#define BYTE_PER_PTR (sizeof(uint32_t)) //!< 先统一4字节处理方式
#define BITS_PER_BYTE (8)
#define BITS_PER_PTR (sizeof(uint32_t) * BITS_PER_BYTE)

int appfs_init(fs_info_t *fs)
{
    int ret = 0;
    assert(fs);
    fs->cb.hw_init_fs_for_block(fs);
    fs_info_t *fs_info = (fs_info_t *)fs->mem_addr;

    printk("fs->mem_addr:0x%lx\n", fs->mem_addr);
    fs->save = fs_info->save;

    /* 掉电保护：恢复中断的 dirinfo 操作 */
    ret = appfs_dirinfo_recover(fs);
    if (ret < 0)
    {
        printk("appfs: dirinfo recover failed (ret=%d)\n", ret);
    }

    return ret;
}
static int mem_set_bits(uint32_t *buf, int start, int end)
{
    assert(buf);
    assert(start >= 0);
    assert(end >= 0);
    assert(start <= end);

    for (int i = start; i <= end; i++)
    {
        int block_inx = i / (BITS_PER_PTR);
        int block_bit = i % (BITS_PER_PTR);
        buf[block_inx] |= (1UL << block_bit);
    }

    return 0;
}
static int mem_clear_bits(uint32_t *buf, int start, int end)
{
    assert(buf);
    assert(start >= 0);
    assert(end >= 0);
    assert(start <= end);

    for (int i = start; i <= end; i++)
    {
        int block_inx = i / (BITS_PER_PTR);
        int block_bit = i % (BITS_PER_PTR);
        buf[block_inx] &= ~(1UL << block_bit);
    }

    return 0;
}
static int appfs_get_available_block_nr(fs_info_t *info)
{
    assert(info);
    int ret;
    int j = 0;
    int block_nr = 0;
    int total_nr = 0;

    for (int i = info->save.blockinfo_inx; i < (info->save.blockinfo_nr + info->save.blockinfo_inx) && j < info->save.block_nr; i++, j++)
    {
        ret = info->cb.hw_read_block(info, i, info->buf, info->save.block_size);
        if (ret < 0)
        {
            return ret;
        }
        uint32_t *buf_ptr = (uint32_t *)info->buf;
        for (int a = 0; a < info->save.block_size / BYTE_PER_PTR; a++)
        {
            for (int m = 0; m < BITS_PER_PTR; m++)
            {
                total_nr++;
                if ((buf_ptr[a] & (1UL << m)))
                {
                    block_nr++;
                }
                if (total_nr >= info->save.block_nr)
                {
                    goto end;
                }
            }
        }
    }
end:
    return block_nr;
}
int appfs_get_available_size(fs_info_t *info)
{
    assert(info);

    return appfs_get_available_block_nr(info) * info->save.block_size;
}
/**
 * 设置块中的某些位为1
 */
static int appfs_blockinfo_bits_set(fs_info_t *info, int st, int end, int is_set)
{
    assert(info);
    int block_inx = -1;
    int block_last_inx = -1;
    int ret = 0;
    for (int i = st; i <= end; i++)
    {
        block_inx = i / (info->save.block_size * BITS_PER_BYTE);

        if (block_last_inx != -1 && block_last_inx != block_inx)
        {
            ret = info->cb.hw_write_and_erase_block(info, info->save.blockinfo_inx + block_last_inx, info->buf, info->save.block_size);
            if (ret < 0)
            {
                return ret;
            }
        }

        int block_bit = i % (info->save.block_size * BITS_PER_BYTE);

        if (block_last_inx == -1 || block_last_inx != block_inx)
        {
            ret = info->cb.hw_read_block(info, info->save.blockinfo_inx + block_inx, info->buf, info->save.block_size);
            if (ret < 0)
            {
                return ret;
            }
        }
        if (is_set)
        {
            info->buf[block_bit / BITS_PER_PTR] |= (1UL << (block_bit % BITS_PER_PTR));
        }
        else
        {
            info->buf[block_bit / BITS_PER_PTR] &= ~(1UL << (block_bit % BITS_PER_PTR));
        }
        block_last_inx = block_inx;
    }
    if (end - st >= 0)
    {
        // 更新最后一个块
        ret = info->cb.hw_write_and_erase_block(info, info->save.blockinfo_inx + block_last_inx, info->buf, info->save.block_size);
        if (ret < 0)
        {
            return ret;
        }
    }
    return ret;
}

/**
 * @brief 格式化文件系统
 *
 */
int appfs_format(fs_info_t *fs, int file_nr)
{
    assert(fs);
    assert(file_nr > 0);

    int ret = 0;
    fs->cb.hw_init_fs_for_block(fs);

    // 擦除所有块
    for (int i = 0; i < fs->save.block_nr; i++)
    {
        ret = fs->cb.hw_erase_block(fs, i);
        if (ret < 0)
        {
            return ret;
        }
    }
    strcpy(fs->save.magic, APPFS_MAGIC);
    fs->save.version = APPFS_VERSION;
    // 初始化文件系统信息
    fs->save.blockinfo_inx = 1;
    fs->save.blockinfo_nr = ROUND_UP(fs->save.block_nr, fs->save.block_size * 8);

    fs->save.dirinfo_inx = fs->save.blockinfo_inx + fs->save.blockinfo_nr;
    fs->save.dirinfo_nr = ROUND_UP(file_nr * sizeof(dir_info_t), fs->save.block_size);

    /* 掉电保护：备份块位于 dirinfo 区域之后 */
    fs->save.backup_inx = fs->save.dirinfo_inx + fs->save.dirinfo_nr;

    /* 清理工作缓冲区（block 0 已在上方擦除，稍后写入超级块覆盖） */
    memset(fs->buf, 0, fs->save.block_size);
    for (int i = fs->save.dirinfo_inx; i < fs->save.dirinfo_inx + fs->save.dirinfo_nr; i++)
    {
        ret = fs->cb.hw_write_and_erase_block(fs, i, fs->buf, fs->save.block_size);
        if (ret < 0)
        {
            return ret;
        }
    }
    ret = appfs_blockinfo_bits_set(fs, 0, fs->save.backup_inx, 0);
    if (ret < 0)
    {
        return ret;
    }

    ret = fs->cb.hw_write_and_erase_block(fs, 0, fs, MIN(sizeof(fs_info_t), fs->save.block_size));
    return ret;
}
/**
 * @brief 查找连续的count个块
 *
 * @param info
 * @param st
 * @param end
 * @param count
 * @return int
 */
static inline int calculate_block_index(int i, int j, int m, fs_info_t *info)
{
    return i * (info->save.block_size * BITS_PER_BYTE) + j * BITS_PER_PTR + m;
}

/**
 * @brief 查找连续的count个块并设置为已使用
 * 1. 从blockinfo_inx开始查找
 * 2. 查找到count个连续的块
 * 3. 设置这些块为已使用
 * 4. 返回起始块号和结束块号
 * @param info
 * @param st
 * @param end
 * @param count
 *
 */
int appfs_find_set_blocks(fs_info_t *info, int *st, int *end, int count)
{
    assert(st);
    assert(end);
    assert(info);
    int ret = 0;
    int state_flag = 0; //!< 0:未找到 1:找到起始块 2:找到结束块
    int count_cur = 0;  //!< 当前计数

    for (int i = 0; i < info->save.blockinfo_nr; i++)
    {
        ret = info->cb.hw_read_block(info, info->save.blockinfo_inx + i, info->buf, info->save.block_size);
        if (ret < 0)
        {
            return ret;
        }
        for (int j = 0; j < info->save.block_size / BYTE_PER_PTR; j++)
        {
            for (int m = 0; m < BITS_PER_PTR; m++)
            {
                if ((info->buf[j] & (1UL << m)))
                {
                    switch (state_flag)
                    {
                    case 0:
                        *st = calculate_block_index(i, j, m, info); //!< 计算起始块号
                        state_flag = 1;
                        count_cur++;
                        break;
                    case 1:
                        count_cur++;
                        if (count_cur >= count)
                        {
                            *end = calculate_block_index(i, j, m, info); //!< 计算结束块号
                            state_flag = 2;
                            goto __next;
                        }
                        break;
                    }
                }
                else
                {
                    *st = 0;
                    *end = 0;
                    count_cur = 0;
                    state_flag = 0;
                }
            }
        }
    }
    if (count_cur < count)
    {
        printk("appfs mem is low.\n");
        return -1;
    }
__next:
    ret = appfs_blockinfo_bits_set(info, *st, *end, 0);
#if 0
    if (ret >= 0)
    {
        printf("st:%d end %d.\n", *st, *end);
    }
#endif
    return ret;
}

/**
 * @brief 查找连续 count 个空闲块（只读扫描，不修改位图）
 *
 * 与 appfs_find_set_blocks 逻辑相同，但跳过最后的 blockinfo_bits_set。
 * 用于掉电保护：先查块→写目录项→再标记，确保目录项是真相源。
 */
int appfs_find_blocks(fs_info_t *info, int *st, int *end, int count)
{
    assert(st);
    assert(end);
    assert(info);
    int ret = 0;
    int state_flag = 0;
    int count_cur = 0;

    for (int i = 0; i < info->save.blockinfo_nr; i++)
    {
        ret = info->cb.hw_read_block(info, info->save.blockinfo_inx + i,
                                      info->buf, info->save.block_size);
        if (ret < 0)
            return ret;

        for (int j = 0; j < info->save.block_size / BYTE_PER_PTR; j++)
        {
            for (int m = 0; m < BITS_PER_PTR; m++)
            {
                if ((info->buf[j] & (1UL << m)))
                {
                    switch (state_flag)
                    {
                    case 0:
                        *st = calculate_block_index(i, j, m, info);
                        state_flag = 1;
                        count_cur++;
                        break;
                    case 1:
                        count_cur++;
                        if (count_cur >= count)
                        {
                            *end = calculate_block_index(i, j, m, info);
                            state_flag = 2;
                            goto __find_done;
                        }
                        break;
                    }
                }
                else
                {
                    *st = 0;
                    *end = 0;
                    count_cur = 0;
                    state_flag = 0;
                }
            }
        }
    }
    if (count_cur < count)
    {
        printk("appfs mem is low.\n");
        return -1;
    }
__find_done:
    return 0;
}

/**
 * @brief 标记块范围为已使用（位图写 0）
 */
int appfs_mark_blocks_used(fs_info_t *info, int st, int end)
{
    return appfs_blockinfo_bits_set(info, st, end, 0);
}

/**
 * @brief 标记块范围为空闲（位图写 1）
 */
int appfs_mark_blocks_free(fs_info_t *info, int st, int end)
{
    return appfs_blockinfo_bits_set(info, st, end, 1);
}

/* ================================================================
 * dirinfo 原子写入（掉电保护核心）
 * ================================================================ */

/**
 * @brief 原子写入一个 dirinfo 块
 *
 * 协议：
 *   1. 在 buf 末尾暂存 target_block（覆盖 last entry 的 ref）
 *   2. 写备份块 [data][target_block]
 *   3. 恢复 buf 末尾
 *   4. 写目标块（erase + write）
 *   5. 清除备份块
 *
 * 掉电恢复：若备份块末尾的 target_block 指向有效 dirinfo 范围，
 * 且目标块全 0xFF（损坏），则从备份恢复。
 */
int appfs_dirinfo_atomic_write(fs_info_t *info, int block_idx, void *new_data)
{
    int target = info->save.dirinfo_inx + block_idx;
    int backup = info->save.backup_inx;
    int bs = info->save.block_size;
    int ret;

    /* 1. 暂存 buf 末尾 4 字节，覆盖为 target_block */
    uint32_t *tail_ptr = (uint32_t *)((uint8_t *)new_data + bs - sizeof(uint32_t));
    uint32_t saved_tail = *tail_ptr;
    *tail_ptr = (uint32_t)target;

    /* 2. 写备份块 */
    ret = info->cb.hw_write_and_erase_block(info, backup, new_data, bs);
    if (ret < 0)
    {
        *tail_ptr = saved_tail;
        return ret;
    }

    /* 3. 恢复 buf 末尾 */
    *tail_ptr = saved_tail;

    /* 4. 写目标块 */
    ret = info->cb.hw_write_and_erase_block(info, target, new_data, bs);
    if (ret < 0)
    {
        /* 备份仍有效，下次 mount 可恢复 */
        return ret;
    }

    /* 5. 清除备份 */
    ret = info->cb.hw_erase_block(info, backup);
    return ret;
}

/**
 * @brief 检查 dirinfo 块数据是否"看起来合理"
 *
 * 用于验证备份块数据未被部分写入破坏。
 * 合理条件：每个条目的 name[0] 为 '\0'（空）或可打印 ASCII，block_inx 在有效范围。
 *
 * @return 1 合理，0 不合理
 */
static int appfs_dirinfo_block_looks_valid(fs_info_t *info, void *data)
{
    int entries = info->save.block_size / (int)sizeof(dir_info_t);
    dir_info_t *dirs = (dir_info_t *)data;
    int valid_count = 0; /* 有效条目计数，防止全 0xFF 块被误判 */

    for (int i = 0; i < entries; i++)
    {
        char first_char = dirs[i].name[0];

        /* 空条目：name[0] == '\0'，block_inx 应为 0 */
        if (first_char == '\0')
        {
            if (dirs[i].block_inx != 0 || dirs[i].size != 0)
            {
                return 0; /* 空条目但元数据非零 → 异常 */
            }
            continue;
        }

        /* 非空条目：name[0] 应为可打印 ASCII */
        if (first_char < 0x20 || first_char > 0x7E)
        {
            if (first_char != (char)0xFF)
            {
                return 0; /* 非空非可打印非 0xFF → 垃圾数据 */
            }
            /* 全 0xFF 条目表示擦除后未写入 → 跳过 */
            continue;
        }

        /* block_inx 应在有效范围 */
        if (dirs[i].block_inx < 0 ||
            dirs[i].block_inx >= info->save.block_nr)
        {
            return 0;
        }

        /* size 不应为负 */
        if (dirs[i].size < 0)
        {
            return 0;
        }

        valid_count++;
    }

    /* 至少需要一个有效条目，防止全 0xFF（擦除态）被误认为有效 */
    return valid_count > 0 ? 1 : 0;
}

/**
 * @brief 挂载时检查并恢复中断的 dirinfo 操作
 *
 * @return 0 无恢复或恢复成功，<0 错误
 */
int appfs_dirinfo_recover(fs_info_t *info)
{
    int backup = info->save.backup_inx;
    int bs = info->save.block_size;
    int ret;

    /* 1. 读备份块 */
    ret = info->cb.hw_read_block(info, backup, info->buf, bs);
    if (ret < 0)
        return ret;

    /* 2. 提取末尾 target_block */
    uint32_t target_block = *(uint32_t *)((uint8_t *)info->buf + bs - sizeof(uint32_t));

    /* 3. 验证：target_block 必须在 dirinfo 有效范围内 */
    if (target_block < (uint32_t)info->save.dirinfo_inx ||
        target_block >= (uint32_t)(info->save.dirinfo_inx + info->save.dirinfo_nr))
    {
        /* backup 无效（target_block 越界），擦除清理 */
        ret = info->cb.hw_erase_block(info, backup);
        return ret < 0 ? ret : 0;
    }

    /* 4. 校验备份数据合理性（防止部分写入的备份被错误恢复） */
    if (!appfs_dirinfo_block_looks_valid(info, info->buf))
    {
        printk("appfs: backup data corrupted, discarding\n");
        ret = info->cb.hw_erase_block(info, backup);
        return ret < 0 ? ret : 0;
    }

    /* 5. 检查目标块是否损坏（全 0xFF = 擦除后未写入） */
    ret = info->cb.hw_read_block(info, (int)target_block,
                                  info->buf, bs);
    if (ret < 0)
        return ret;

    int all_ff = 1;
    uint8_t *p = (uint8_t *)info->buf;
    for (int i = 0; i < bs; i++)
    {
        if (p[i] != 0xFF)
        {
            all_ff = 0;
            break;
        }
    }

    if (!all_ff)
    {
        /* 目标块正常：步骤 4 已成功，backup 是残留的，直接清除 */
        ret = info->cb.hw_erase_block(info, backup);
        return ret;
    }

    /* 6. 目标块损坏（全 0xFF），从备份恢复 */
    printk("appfs: recovering dirinfo block %d from backup\n",
           (int)target_block);

    ret = info->cb.hw_read_block(info, backup, info->buf, bs);
    if (ret < 0)
        return ret;

    /* 恢复 ref 字段为 0（备份末尾被 target_block 覆盖） */
    *(uint32_t *)((uint8_t *)info->buf + bs - sizeof(uint32_t)) = 0;

    ret = info->cb.hw_write_and_erase_block(info, (int)target_block,
                                             info->buf, bs);
    if (ret < 0)
        return ret;

    /* 7. 清除备份 */
    ret = info->cb.hw_erase_block(info, backup);
    return ret;
}
/* ================================================================
 * 目录遍历辅助
 * ================================================================ */

/**
 * @brief 目录遍历回调函数类型
 * @param info   文件系统信息
 * @param entry  当前目录项（位于 info->buf 内）
 * @param block_idx 目录块索引（相对于 dirinfo_inx，即外层循环的 i）
 * @param entry_idx 块内条目索引（内层循环的 j）
 * @param user   用户数据
 * @return 0 继续遍历，>0 提前停止，<0 错误
 */
typedef int (*dirinfo_iter_cb_t)(fs_info_t *info, dir_info_t *entry,
                                  int block_idx, int entry_idx, void *user);

/**
 * @brief 遍历所有目录项
 * @return 0 遍历完成无匹配，>0 回调提前停止（匹配成功），<0 IO 错误
 */
static int appfs_foreach_dirinfo(fs_info_t *info, dirinfo_iter_cb_t cb, void *user)
{
    int ret;

    for (int i = 0; i < info->save.dirinfo_nr; i++)
    {
        ret = info->cb.hw_read_block(info, info->save.dirinfo_inx + i,
                                      info->buf, info->save.block_size);
        if (ret < 0)
        {
            return ret;
        }
        int entries = info->save.block_size / (int)sizeof(dir_info_t);
        for (int j = 0; j < entries; j++)
        {
            dir_info_t *dir = &((dir_info_t *)info->buf)[j];
            int cb_ret = cb(info, dir, i, j, user);
            if (cb_ret != 0)
            {
                return cb_ret;
            }
        }
    }

    return 0;
}

/* 回调：检查文件是否存在 */
static int check_exist_cb(fs_info_t *info, dir_info_t *entry,
                           int blk, int idx, void *user)
{
    (void)info; (void)blk; (void)idx;
    if (strcmp(entry->name, (const char *)user) == 0)
        return 1;
    return 0;
}

static int appfs_check_file_exist(fs_info_t *info, const char *name)
{
    assert(info);
    assert(name);
    int ret = appfs_foreach_dirinfo(info, check_exist_cb, (void *)name);
    return ret > 0 ? -1 : ret;
}
/**
 * @brief 创建文件
 * 1. 检查文件是否存在
 * 2. 查找连续的块并设置为已使用
 * 3. 设置文件信息
 * 4. 更新目录信息
 * @param info
 * @param path
 * @param size
 */
int appfs_create_file(fs_info_t *info, const char *path, int size)
{
    assert(info);
    assert(path);

    int ret = -1;
    int st = 0;
    int end = 0;

    ret = appfs_check_file_exist(info, path);
    if (ret < 0)
    {
        return -EEXIST;
    }

    /* 掉电保护：先查找块（不标记），写完目录项后再标记 */
    if (size != 0)
    {
        ret = appfs_find_blocks(info, &st, &end,
                                 ROUND_UP(size, info->save.block_size));
        if (ret < 0)
        {
            return ret;
        }
    }

    for (int i = 0; i < info->save.dirinfo_nr; i++)
    {
        assert(info->cb.hw_read_block);
        ret = info->cb.hw_read_block(info, info->save.dirinfo_inx + i,
                                      info->buf, info->save.block_size);
        if (ret < 0)
        {
            return ret;
        }
        for (int j = 0; j < info->save.block_size / sizeof(dir_info_t); j++)
        {
            dir_info_t *dir_info = &((dir_info_t *)info->buf)[j];
            if (dir_info->name[0] == '\0')
            {
                /* 设置文件信息 */
                dir_info->block_inx = st;
                dir_info->size = size;
                dir_info->ref = 0;
                strncpy(dir_info->name, path, APPFS_FILE_NAME_MAX);
                dir_info->name[APPFS_FILE_NAME_MAX - 1] = '\0';

                /* 原子写入目录项（先备份，再擦写） */
                ret = appfs_dirinfo_atomic_write(info, i, info->buf);
                if (ret < 0)
                {
                    return ret;
                }

                /* 目录项已持久化，再标记块为已使用 */
                if (size != 0)
                {
                    ret = appfs_mark_blocks_used(info, st, end);
                    if (ret < 0)
                    {
                        /* 块标记失败但目录项已写：
                         * 下次挂载 fsck 会从目录项修复 */
                        return ret;
                    }
                }
                return 0;
            }
        }
    }

    return ret;
}
/**
 * @brief 写文件
 * 1. 查找文件
 * 2. 设置文件块为未使用
 * 3. 更新目录信息
 *
 * @param info
 * @param path
 * @param offset
 * @return int  0:成功 -1:失败
 */
/**
 * @brief 内部写入实现，直接使用dir_info指针，避免重复查找
 */
int appfs_write_file_inner(fs_info_t *info, const dir_info_t *dir_info, void *data, int size, int offset)
{
    assert(info);
    assert(data);
    assert(dir_info);

    int ret = 0;
    int write_len = 0;

    // 计算块号
    int block_inx = dir_info->block_inx;
    int block_offset_inx = ROUND_DOWN(offset, info->save.block_size);
    /* 精确计算需要写入的块数：从offset所在块到offset+size所在块
     * 修复原实现中block_nr偏大导致多余空写（read-modify-erase-write 0字节）的问题 */
    int block_nr = ROUND_UP(offset + size, info->save.block_size) - block_offset_inx;

    block_nr = MIN(block_nr, ROUND_UP(dir_info->size - offset, info->save.block_size));

    for (int k = 0; k < block_nr && write_len < dir_info->size && size > 0; k++)
    {
        // 写入数据
        int write_size = MIN(size, info->save.block_size - (offset % info->save.block_size));

        write_size = MIN(dir_info->size - offset, write_size);

        if (write_size != info->save.block_size)
        {
            ret = info->cb.hw_read_block(info, block_inx + k + block_offset_inx, info->buf, info->save.block_size);
            if (ret < 0)
            {
                return ret;
            }
        }

        // 从data + k * info->save.block_size拷贝write_size大小的数据到buf
        memcpy((uint8_t *)(info->buf) + (offset % info->save.block_size), data + write_len, write_size);
        // 写入块
        ret = info->cb.hw_write_and_erase_block(info, block_inx + k + block_offset_inx, info->buf, info->save.block_size);
        if (ret < 0)
        {
            return ret;
        }
        offset = 0;
        write_len += write_size;
        size -= write_size;
    }
    return write_len;
}
int appfs_write_file(fs_info_t *info, const char *name, void *data, int size, int offset)
{
    assert(info);
    assert(data);

    const dir_info_t *dir_info = appfs_find_file_by_name(info, name);

    if (!dir_info)
    {
        return -ENOENT;
    }
    return appfs_write_file_inner(info, dir_info, data, size, offset);
}
int appfs_read_file(fs_info_t *info, const char *name, void *data, int size, int offset)
{
    assert(info);
    assert(data);

    int ret = 0;
    int read_len = 0;

    const dir_info_t *dir_info = appfs_find_file_by_name(info, name);

    if (!dir_info)
    {
        return -ENOENT;
    }
    // 计算块号
    int block_inx = dir_info->block_inx;
    int block_offset_inx = ROUND_DOWN(offset, info->save.block_size);
    /* 精确计算需要读取的块数，与appfs_write_file保持一致 */
    int block_nr = ROUND_UP(offset + size, info->save.block_size) - block_offset_inx;

    block_nr = MIN(block_nr, ROUND_UP(dir_info->size - offset, info->save.block_size));

    for (int k = 0; k < block_nr && read_len < dir_info->size && size > 0; k++)
    {
        // 写入数据
        int read_size = MIN(size, info->save.block_size - (offset % info->save.block_size));

        read_size = MIN(dir_info->size - offset, read_size);
        ret = info->cb.hw_read_block(info, block_inx + k + block_offset_inx, info->buf, info->save.block_size);
        if (ret < 0)
        {
            return ret;
        }

        memcpy(data + read_len, (uint8_t *)(info->buf) + (offset % info->save.block_size), read_size);
        offset = 0;
        read_len += read_size;
        size -= read_size;
    }
    return read_len;
}
/* 回调：按名称覆写目录项（原子写入） */
struct write_dirinfo_user {
    dir_info_t *new_info;
};

static int write_dirinfo_cb(fs_info_t *info, dir_info_t *entry,
                             int blk, int idx, void *user)
{
    (void)idx;
    struct write_dirinfo_user *u = (struct write_dirinfo_user *)user;
    if (strcmp(entry->name, u->new_info->name) != 0)
        return 0;

    *entry = *u->new_info;
    int ret = appfs_dirinfo_atomic_write(info, blk, info->buf);
    return ret < 0 ? ret : 1; /* 1 = 成功停止 */
}

static int appfs_write_dirinfo(fs_info_t *info, dir_info_t *in_dir_info)
{
    assert(info);
    assert(in_dir_info);
    struct write_dirinfo_user u = { .new_info = in_dir_info };
    int ret = appfs_foreach_dirinfo(info, write_dirinfo_cb, &u);
    /* ret > 0 表示找到并写入成功，<0 错误，0 表示未找到 */
    return ret > 0 ? 0 : (ret < 0 ? ret : -1);
}
/* 回调：按名称清零目录项（原子写入） */
static int delete_dirinfo_cb(fs_info_t *info, dir_info_t *entry,
                              int blk, int idx, void *user)
{
    (void)idx;
    if (strcmp(entry->name, (const char *)user) != 0)
        return 0;
    memset(entry, 0, sizeof(dir_info_t));
    int ret = appfs_dirinfo_atomic_write(info, blk, info->buf);
    return ret < 0 ? ret : 1;
}

/**
 * @brief 删除目录信息
 * @return int 0:成功 -ENOENT:文件不存在
 */
static int appfs_delete_dirinfo_by_name(fs_info_t *info, const char *name)
{
    assert(info);
    assert(name);
    int ret = appfs_foreach_dirinfo(info, delete_dirinfo_cb, (void *)name);
    return ret > 0 ? 0 : (ret < 0 ? ret : -ENOENT);
}
const dir_info_t *appfs_dir_info_get_next(fs_info_t *info, const dir_info_t *cur)
{
    assert(info);
    assert(cur);

    for (const dir_info_t *cur_dir = (const dir_info_t *)cur + 1;
         (unsigned long)cur_dir < info->mem_addr + (info->save.dirinfo_inx + info->save.dirinfo_nr) * info->save.block_size;
         cur_dir++)
    {
        if (cur_dir->name[0] == '\0')
        {
            continue;
        }
        return cur_dir;
    }
    return NULL;
}
const dir_info_t *appfs_dir_info_get_first(fs_info_t *info)
{
    assert(info);
    for (const dir_info_t *cur_dir = (const dir_info_t *)(info->mem_addr + (info->save.dirinfo_inx * info->save.block_size));
         (unsigned long)cur_dir < info->mem_addr + (info->save.dirinfo_inx + info->save.dirinfo_nr) * info->save.block_size;
         cur_dir++)
    {
        if (cur_dir->name[0] == '\0')
        {
            continue;
        }
        return cur_dir;
    }
    return NULL;
}
const dir_info_t *appfs_dir_info_get_index(fs_info_t *info, int index)
{
    assert(info);
    int i = 0;
    for (const dir_info_t *cur_dir = (const dir_info_t *)(info->mem_addr + (info->save.dirinfo_inx * info->save.block_size));
         (unsigned long)cur_dir < info->mem_addr + (info->save.dirinfo_inx + info->save.dirinfo_nr) * info->save.block_size;
         cur_dir++)
    {
        if (cur_dir->name[0] == '\0')
        {
            continue;
        }
        if (i == index)
        {
            return cur_dir;
        }
        i++;
    }
    return NULL;
}
const int appfs_get_dir_info_size(fs_info_t *info)
{
    assert(info);
    int i = 0;
    for (const dir_info_t *cur_dir = (const dir_info_t *)(info->mem_addr + (info->save.dirinfo_inx * info->save.block_size));
         (unsigned long)cur_dir < info->mem_addr + (info->save.dirinfo_inx + info->save.dirinfo_nr) * info->save.block_size;
         cur_dir++)
    {
        if (cur_dir->name[0] == '\0')
        {
            continue;
        }
        i++;
    }
    return i;
}
/**
 * 通过文件名查找文件
 */
const dir_info_t *appfs_find_file_by_name(fs_info_t *info, const char *name)
{
    assert(info);
    assert(name);

    for (int i = 0; i < info->save.dirinfo_nr; i++)
    {
        int ret = info->cb.hw_read_block(info, info->save.dirinfo_inx + i, info->buf, info->save.block_size);
        if (ret < 0)
            return NULL;
        for (int j = 0; j < info->save.block_size / sizeof(dir_info_t); j++)
        {
            const dir_info_t *dir_info = &((dir_info_t *)info->buf)[j];
            if (strcmp(dir_info->name, name) == 0)
                return (const dir_info_t *)(info->mem_addr + (info->save.dirinfo_inx + i) * info->save.block_size + j * sizeof(dir_info_t));
        }
    }

    return NULL;
}
/**
 * 通过尾块查找文件
 */
static const dir_info_t *appfs_find_file_by_tail_block(fs_info_t *info, int tail_block_inx)
{
    assert(info);

    for (int i = 0; i < info->save.dirinfo_nr; i++)
    {
        int ret = info->cb.hw_read_block(info, info->save.dirinfo_inx + i, info->buf, info->save.block_size);
        if (ret < 0)
            return NULL;
        for (int j = 0; j < info->save.block_size / sizeof(dir_info_t); j++)
        {
            dir_info_t *dir_info = &((dir_info_t *)info->buf)[j];
            if (dir_info->block_inx + ROUND_UP(dir_info->size, info->save.block_size) == tail_block_inx)
                return (const dir_info_t *)(info->mem_addr + (info->save.dirinfo_inx + i) * info->save.block_size + j * sizeof(dir_info_t));
        }
    }

    return NULL;
}
/**
 * 通过头块查找文件
 */
static const dir_info_t *appfs_find_file_by_head_block(fs_info_t *info, int head_block_inx)
{
    assert(info);

    /* block_inx=0 表示零大小文件或无数据，不是真正的数据块首块 */
    if (head_block_inx <= 0)
        return NULL;

    for (int i = 0; i < info->save.dirinfo_nr; i++)
    {
        int ret = info->cb.hw_read_block(info, info->save.dirinfo_inx + i, info->buf, info->save.block_size);
        if (ret < 0)
            return NULL;
        for (int j = 0; j < info->save.block_size / sizeof(dir_info_t); j++)
        {
            const dir_info_t *dir_info = &((dir_info_t *)info->buf)[j];
            if (dir_info->block_inx == head_block_inx &&
                dir_info->size > 0)
                return (const dir_info_t *)(info->mem_addr + (info->save.dirinfo_inx + i) * info->save.block_size + j * sizeof(dir_info_t));
        }
    }

    return NULL;
}
/**
 * 将文件移动到指定的块上
 */
static const dir_info_t *appfs_move_file_to_block(fs_info_t *info, int file_block_inx, int move_to_block_inx)
{
    assert(info);

    const dir_info_t *dir_info = NULL;
    int ret;

    // printf("move file %d to %d.\n", file_block_inx, move_to_block_inx);

    // 通过头块查找文件
    dir_info = appfs_find_file_by_head_block(info, file_block_inx);
    if (dir_info == NULL)
        return NULL; /* 孤儿块，由调用者处理 */
    int old_block_inx = dir_info->block_inx;
    int num_blocks = ROUND_UP(dir_info->size, info->save.block_size);

    /* 逆序拷贝：避免源/目标区域重叠时数据被覆盖 */
    for (int k = num_blocks - 1; k >= 0; k--)
    {
        // 读取块
        ret = info->cb.hw_read_block(info, old_block_inx + k,
                                     info->buf, info->save.block_size);
        if (ret < 0)
        {
            /*TODO:错误处理*/
            return NULL;
        }
        // 写入块
        ret = info->cb.hw_write_and_erase_block(info, move_to_block_inx + k,
                                                 info->buf, info->save.block_size);
        if (ret < 0)
        {
            /*TODO:错误处理*/
            return NULL;
        }
    }

    /* 掉电保护：先原子更新 dirinfo，再标记新块，最后释放旧块 */
    for (int i = 0; i < info->save.dirinfo_nr; i++)
    {
        ret = info->cb.hw_read_block(info, info->save.dirinfo_inx + i,
                                      info->buf, info->save.block_size);
        if (ret < 0)
        {
            return NULL;
        }
        for (int j = 0; j < info->save.block_size / sizeof(dir_info_t); j++)
        {
            dir_info_t *dir_info_tmp = &((dir_info_t *)info->buf)[j];
            if (dir_info_tmp->block_inx == file_block_inx)
            {
                dir_info_tmp->block_inx = move_to_block_inx;
                /* 原子写入目录项 */
                ret = appfs_dirinfo_atomic_write(info, i, info->buf);
                if (ret < 0)
                {
                    return NULL;
                }
                goto __mark_blocks;
            }
        }
    }
__mark_blocks:

    /* 目录项已更新，标记新块为已使用 */
    ret = appfs_mark_blocks_used(info, move_to_block_inx,
            move_to_block_inx + num_blocks - 1);
    if (ret < 0)
    {
        return NULL;
    }

    /* 释放旧块 */
    ret = appfs_mark_blocks_free(info, old_block_inx,
            old_block_inx + num_blocks - 1);
    if (ret < 0)
    {
        return NULL;
    }

    return dir_info;
}

/**
 * 删除文件
 */
int appfs_delete_file(fs_info_t *info, const char *name)
{
    assert(info);
    assert(name);
    int ret = 0;
    const dir_info_t *dir_info = NULL;

    // 通过文件名查找文件
    dir_info = appfs_find_file_by_name(info, name);
    if (dir_info == NULL)
    {
        printk("file is not found!\n");
        return -1;
    }
    if (dir_info->ref != 0)
    {
        printk("delete filed, ref not is 0.\n");
        return -1;
    }

    /* 掉电保护：先清除目录项（原子写入），再释放块 */
    int old_block_inx = dir_info->block_inx;
    int old_block_count = ROUND_UP(dir_info->size, info->save.block_size);

    ret = appfs_delete_dirinfo_by_name(info, name);
    if (ret < 0)
    {
        printk("delete dirinfo failed!\n");
        return ret;
    }

    /* 注意：dir_info 指向 flash 内存映射，delete_dirinfo 后已被清零，
     *       必须使用之前保存的 old_block_inx/old_block_count */
    if (old_block_count > 0)
    {
        /* 目录项已清除，再释放块。
         * 掉电在这里：块泄漏，下次挂载 fsck 会修复 */
        ret = appfs_mark_blocks_free(info, old_block_inx,
                old_block_inx + old_block_count - 1);
        if (ret < 0)
        {
            return ret;
        }
    }
    return 0;
}
/**
 * 截断文件大小，只更新dir_info的size，不释放块不整理文件系统。
 * 块会在后续写入时由 appfs_write 中的 resize 逻辑重新分配。
 */
int appfs_file_truncate(fs_info_t *info, const dir_info_t *dir_info, int size)
{
    int ret;
    dir_info_t new_info = *dir_info;
    /* 必须在 flash 写入前保存，因为 dir_info 可能指向 flash 内存映射 */
    int old_block_inx = dir_info->block_inx;
    int old_size = dir_info->size;
    int old_block_count = old_size > 0 ?
        ROUND_UP(old_size, info->save.block_size) : 0;

    new_info.size = size;
    new_info.block_inx = 0;

    /* 掉电保护：先更新目录项（原子），再释放旧块 */
    ret = appfs_write_dirinfo(info, &new_info);
    if (ret < 0)
    {
        return ret;
    }

    if (old_size > 0 && old_block_inx > 0)
    {
        ret = appfs_mark_blocks_free(info, old_block_inx,
                old_block_inx + old_block_count - 1);
        if (ret < 0)
        {
            return ret;
        }
    }
    return 0;
}
/**
 * 重设大小，会导致所有的数据消失
 * @param info
 * @param dir_info
 * @param size
 * @return <0 fail, >=0 旧大小
 */
int appfs_file_resize_raw(fs_info_t *info, const dir_info_t *dir_info, int size)
{
    int ret;
    int old_size = dir_info->size;
    int new_size = size;
    int old_block_inx = dir_info->block_inx;
    int old_block_count = old_size > 0 ?
        ROUND_UP(old_size, info->save.block_size) : 0;

    if (new_size == old_size)
    {
        return old_size;
    }

    int st = 0;
    int end = 0;

    /* 掉电保护：先查找新块（不标记），更新目录项（原子），再标记新块，最后释放旧块 */
    if (new_size > 0)
    {
        ret = appfs_find_blocks(info, &st, &end,
                                 ROUND_UP(new_size, info->save.block_size));
        if (ret < 0)
        {
            return ret;
        }
    }

    /* 原子写入新目录项 */
    dir_info_t new_info = *dir_info;
    new_info.block_inx = st;
    new_info.size = new_size;
    ret = appfs_write_dirinfo(info, &new_info);
    if (ret < 0)
    {
        return ret;
    }

    /* 目录项已持久化，标记新块为已使用 */
    if (new_size > 0)
    {
        ret = appfs_mark_blocks_used(info, st, end);
        if (ret < 0)
        {
            /* 标记失败但目录项已更新：fsck 会修复 */
            return ret;
        }
    }

    /* 释放旧块（放在最后，避免提前释放导致数据丢失） */
    if (old_size > 0 && old_block_inx > 0)
    {
        ret = appfs_mark_blocks_free(info, old_block_inx,
                old_block_inx + old_block_count - 1);
        if (ret < 0)
        {
            /* 释放失败：旧块泄漏，fsck 会修复 */
            return ret;
        }

        /* 整理碎片 */
        ret = appfs_arrange_files(info);
        if (ret < 0)
        {
            return ret;
        }
    }

    return 0;
}
/**
 * 重新设置文件大小
 * 如果文件大小发生变化，则会清空所有的文件的所有数据
 */
int appfs_file_resize(fs_info_t *info, const char *name, int size)
{
    assert(info);

    const dir_info_t *dir_info = NULL;

    // 通过文件名查找文件
    dir_info = appfs_find_file_by_name(info, name);
    if (dir_info == NULL)
    {
        printk("file is not found!\n");
        return -1;
    }

    return appfs_file_resize_raw(info, dir_info, size);
}
/**
 * 整理文件，将所有文件整齐排列
 * 1. 遍历所有块
 * 2. 查找空闲块
 * 3. 将文件移动到空闲块
 * @param info 文件系统信息
 * @return int 0:成功 -1:失败
 */
int appfs_arrange_files(fs_info_t *info)
{
    int last_idle_block_inx = -1;
    assert(info);
    for (int i = 0; i < info->save.blockinfo_nr; i++)
    {
        int ret;
    again:
        ret = info->cb.hw_read_block(info, info->save.blockinfo_inx + i, info->buf, info->save.block_size);
        if (ret < 0)
        {
            return ret;
        }
        // 遍历每个块
        for (int j = 0; j < info->save.block_size / BYTE_PER_PTR; j++)
        {
            // 遍历每个bit
            for (int m = 0; m < BITS_PER_PTR; m++)
            {
                // 找到使用的块
                if ((info->buf[j] & (1UL << m)) == 0)
                {
                    int block_inx = i * (info->save.block_size * BITS_PER_BYTE) + j * BITS_PER_PTR + m;

                    /* 跳过元数据区域：block 0 ~ backup_inx 是超级块/位图/目录/备份 */
                    if (block_inx <= info->save.backup_inx)
                        continue;

                    if (last_idle_block_inx != -1)
                    {
                        // 遇到中间有空闲块，需要调整使得中间没有空闲块
                        const dir_info_t *dir_info = appfs_move_file_to_block(info, block_inx, last_idle_block_inx);

                        if (dir_info == NULL)
                        {
                            /* 孤儿块：位标志已用但无对应文件（如掉电残留）。
                             * 直接释放该块，恢复扫描。 */
                            appfs_mark_blocks_free(info, block_inx, block_inx);
                            last_idle_block_inx = -1;
                            goto again;
                        }
                        last_idle_block_inx = -1;
                        goto again;
                    }
                }
                else
                {
                    if (last_idle_block_inx == -1 &&
                        /* 只在数据区记录空闲块位置 */
                        (i * (info->save.block_size * BITS_PER_BYTE) + j * BITS_PER_PTR + m) > info->save.backup_inx)
                    {
                        last_idle_block_inx = i * (info->save.block_size * BITS_PER_BYTE) + j * BITS_PER_PTR + m;
                    }
                }
            }
        }
    }

    return 0;
}
/**
 * @brief 文件系统一致性检查与修复
 *
 * 从目录项反推重建块分配位图，用于恢复位图与目录信息不一致的情况。
 * 1. 复位所有数据区位图 bit = 1（全部空闲）
 * 2. 标记元数据区域（block 0 ~ 数据区起始）为已用
 * 3. 遍历所有目录项，标记每个文件占用的块为已用
 *
 * @param info 文件系统信息
 * @return >=0 重建成功（返回数据区位图管理的总块数），<0 错误
 */
int appfs_fsck(fs_info_t *info)
{
    assert(info);

    int ret;
    /* 数据区起始块号 = 备份块之后 */
    int data_start = info->save.backup_inx + 1;

    /* 1. 复位所有数据区位图为空闲 */
    ret = appfs_blockinfo_bits_set(info, data_start, info->save.block_nr - 1, 1);
    if (ret < 0)
    {
        return ret;
    }

    /* 2. 标记元数据区域（含备份块）为已用 */
    ret = appfs_blockinfo_bits_set(info, 0, info->save.backup_inx, 0);
    if (ret < 0)
    {
        return ret;
    }

    /* 3. 遍历目录项，标记文件占用块 */
    for (int i = 0; i < info->save.dirinfo_nr; i++)
    {
        ret = info->cb.hw_read_block(info, info->save.dirinfo_inx + i,
                                      info->buf, info->save.block_size);
        if (ret < 0)
        {
            return ret;
        }
        for (int j = 0; j < info->save.block_size / sizeof(dir_info_t); j++)
        {
            dir_info_t *dir = &((dir_info_t *)info->buf)[j];
            if (dir->name[0] == '\0')
            {
                continue;
            }
            if (dir->size <= 0)
            {
                continue;
            }

            /* 校验条目合法性，防止损坏条目破坏位图 */
            if (dir->block_inx < data_start ||
                dir->block_inx >= info->save.block_nr)
            {
                continue; /* 块号不在数据区范围，跳过 */
            }

            int start = dir->block_inx;
            int end = start + ROUND_UP(dir->size, info->save.block_size) - 1;
            if (end >= info->save.block_nr)
            {
                continue; /* 超出总块数，跳过 */
            }

            ret = appfs_blockinfo_bits_set(info, start, end, 0);
            if (ret < 0)
            {
                return ret;
            }
        }
    }

    return data_start;
}
/**
 * @brief 重命名文件
 *
 * 直接在 flash 上修改 dirinfo 条目的 name 字段（原子写入）。
 * appfs 不支持跨目录 rename（无子目录结构）。
 *
 * @return 0 成功，-EEXIST 新名已存在，-ENOENT 旧文件不存在，<0 其他错误
 */
int appfs_rename_file(fs_info_t *info, const char *old_name, const char *new_name)
{
    assert(info);
    assert(old_name);
    assert(new_name);

    int ret;

    /* 检查新文件名是否已存在 */
    if (appfs_find_file_by_name(info, new_name))
    {
        return -EEXIST;
    }

    /* 查找旧文件 */
    const dir_info_t *old_dir = appfs_find_file_by_name(info, old_name);
    if (!old_dir)
    {
        return -ENOENT;
    }

    /* 构建新目录项（只改名字） */
    dir_info_t new_info;
    memcpy(&new_info, old_dir, sizeof(dir_info_t));
    strncpy(new_info.name, new_name, APPFS_FILE_NAME_MAX);
    new_info.name[APPFS_FILE_NAME_MAX - 1] = '\0';

    /* 找到旧条目在 flash 中的位置并原子写回 */
    int block_size = info->save.block_size;
    for (int i = 0; i < info->save.dirinfo_nr; i++)
    {
        ret = info->cb.hw_read_block(info,
                info->save.dirinfo_inx + i, info->buf, block_size);
        if (ret < 0)
        {
            return ret;
        }

        int entries = block_size / (int)sizeof(dir_info_t);
        for (int j = 0; j < entries; j++)
        {
            dir_info_t *entry = &((dir_info_t *)info->buf)[j];
            if (strcmp(entry->name, old_name) == 0)
            {
                *entry = new_info;
                return appfs_dirinfo_atomic_write(info, i, info->buf);
            }
        }
    }

    return -ENOENT;
}

/**
 * @brief 挂载文件系统（初始化 + 掉电恢复 + 一致性修复）
 *
 * 组合 appfs_init (含 dirinfo_recover) 和 appfs_fsck，
 * 是挂载时的一次性入口。
 *
 * @return 0 成功，<0 错误
 */
int appfs_mount(fs_info_t *info)
{
    int ret;

    ret = appfs_init(info);
    if (ret < 0)
    {
        return ret;
    }

    ret = appfs_fsck(info);
    return ret < 0 ? ret : 0; /* fsck 成功返回 data_start (>0)，统一为 0 */
}

/* 回调：打印文件信息 */
static int print_files_cb(fs_info_t *info, dir_info_t *entry,
                           int blk, int idx, void *user)
{
    (void)info; (void)blk; (void)idx; (void)user;
    if (entry->name[0] == '\0')
        return 0;
    printk("name:%s, block_inx:%d, size:%d\n", entry->name, entry->block_inx, entry->size);
    return 0;
}

/**
 * @brief 打印文件信息
 */
int appfs_print_files(fs_info_t *info)
{
    assert(info);
    int ret = appfs_foreach_dirinfo(info, print_files_cb, NULL);
    return ret < 0 ? ret : 0;
}
