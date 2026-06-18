# appfs 设计文档

## 1. 概述

appfs 是一个专为嵌入式 NOR Flash 设计的**轻量级扁平文件系统**。核心设计目标：

- **零 RAM 元数据缓存**：所有元数据（超级块、位图、目录项）直接读写于内存映射的 Flash 上，不占用额外 RAM
- **扁平命名空间**：无子目录层级，所有文件位于根目录下
- **块分配位图**：通过位图管理块分配状态，位图本身存储于 Flash 上
- **支持 XIP (eXecute In Place)**：通过 `APPFS_IOC_GET_FILE_ADDR` 获取文件在 Flash 中的绝对地址，可直接执行

## 2. 架构分层

```
┌─────────────────────────────────────────────────┐
│  VFS 层（用户接口：open/read/write/close/...）   │
├─────────────────────────────────────────────────┤
│  appfs_vfs.c — VFS 适配层                        │
│  - 将 appfs 挂载为 VFS 文件系统                   │
│  - 通过 blkdev 后端桥接 Flash 硬件操作             │
│  - node->priv 持有 dir_info_t 副本               │
│  - file->priv 持有目录遍历游标（目录）或 NULL（文件）│
├─────────────────────────────────────────────────┤
│  appfs.c — 核心逻辑层                             │
│  - 格式化、文件 CRUD、块分配/释放、碎片整理        │
│  - 通过 hw_callback_t 抽象 Flash 操作             │
├─────────────────────────────────────────────────┤
│  hw_callback_t — 硬件抽象接口                     │
│  - hw_erase_block    → blkdev_erase              │
│  - hw_write_and_erase_block → blkdev_erase + write│
│  - hw_read_block     → blkdev_read               │
│  - hw_init_fs_for_block → no-op（blkdev 已就绪）  │
├─────────────────────────────────────────────────┤
│  blkdev — 块设备驱动层                            │
│  - 提供块读写/擦除接口                            │
│  - 通过 ioctl 暴露 Flash 基地址与几何信息          │
└─────────────────────────────────────────────────┘
```

## 3. Flash 布局

```
┌──────────────┬──────────────────┬──────────────────┬──────────────────────┐
│  Block 0     │  Block [1..N]    │  Block [N+1..M]  │  Block [M+1..END]    │
│  超级块       │  块信息位图区     │  目录信息区       │  数据区              │
│ (fs_info_t)  │  (bitmap)        │  (dir_info[])    │  (file data)         │
└──────────────┴──────────────────┴──────────────────┴──────────────────────┘
```

### 3.1 超级块 (Block 0)

存储 `fs_info_save_t` 结构的文件系统元信息：

| 字段 | 类型 | 说明 |
|------|------|------|
| `magic[8]` | char | 魔数 "APPFS"，用于识别文件系统 |
| `version` | int | 版本号，当前为 1 |
| `blockinfo_inx` | int | 块信息位图起始块号 (固定为 1) |
| `blockinfo_nr` | int | 块信息位图占用块数 `ceil(block_nr / (block_size × 8))` |
| `dirinfo_inx` | int | 目录信息起始块号 |
| `dirinfo_nr` | int | 目录信息占用块数 `ceil(file_nr × sizeof(dir_info_t) / block_size)` |
| `block_inx` | int | 数据区起始块号 |
| `block_nr` | int | Flash 总块数 (从 blkdev 几何信息获取) |
| `block_size` | int | 块大小 (从 blkdev 几何信息获取) |

### 3.2 块信息位图 (Block [1..N])

- 每个 bit 表示一个数据块的分配状态
- **bit = 1**：块**空闲**可用
- **bit = 0**：块已被占用
- 每个位图块可管理 `block_size × 8` 个数据块

### 3.3 目录信息 (Block [N+1..M])

- 存储 `dir_info_t` 数组，每条记录描述一个文件
- `block_inx == 0` 表示该槽位为空
- 固定容量：格式化时由 `file_nr` 参数决定最大文件数

| 字段 | 类型 | 说明 |
|------|------|------|
| `name[52]` | char | 文件名（最长 51 字符） |
| `block_inx` | int | 文件数据起始块号 |
| `size` | int | 文件大小（字节） |
| `ref` | int | 引用计数 |

### 3.4 数据区 (Block [M+1..END])

- 文件数据按块连续分配
- 文件占用块数 = `ceil(file_size / block_size)`
- 支持通过 `appfs_arrange_files` 整理碎片确保数据区紧凑

## 4. 核心数据结构

### 4.1 fs_info_t — 文件系统实例

```c
typedef struct fs_info {
    fs_info_save_t save;    // 超级块持久化信息
    uint32_t *buf;          // 工作缓冲区（block_size 字节）
    unsigned long mem_addr; // Flash 内存映射基地址
    int dev_fd;             // 设备文件描述符
    hw_callback_t cb;       // 硬件操作回调
} fs_info_t;
```

### 4.2 hw_callback_t — 硬件操作回调

```c
typedef struct hw_callback {
    int (*hw_erase_block)(fs_info_t *fs, int block_inx);
    int (*hw_write_and_erase_block)(fs_info_t *fs, int block_inx, void *buf, int size);
    int (*hw_read_block)(fs_info_t *fs, int block_inx, void *buf, int size);
    int (*hw_init_fs_for_block)(fs_info_t *fs);
} hw_callback_t;
```

设计要点：
- 每次 `hw_write_and_erase_block` 内部完成 **先擦除后写入**，Flash 先擦为全 0xFF
- 写前如果写入大小不等于完整 block_size，需要先 `hw_read_block` 读取旧数据做 **Read-Modify-Write**
- Nordic Flash 写入后内存映射立即可见，无需缓存同步

### 4.3 dir_info_t — 目录项

```c
typedef struct dir_info {
    char name[APPFS_FILE_NAME_MAX]; // 文件名（52 字节）
    int block_inx;                  // 数据起始块号（0=空槽）
    int size;                       // 文件大小
    int ref;                        // 引用计数
} dir_info_t;
```

## 5. 核心算法

### 5.1 块分配

采用 **bitmap 首次匹配** 策略：

1. 遍历位图块，在 `info->buf`（工作缓冲区）中逐块读入位图
2. 逐 bit 扫描，遇到 bit=1（空闲）的块即标记为起始块
3. 连续扫描 `count` 个空闲块后确定结束块
4. 调用 `appfs_blockinfo_bits_set` 将这些块在位图中清零（标记为已用）
5. 返回起始块号和结束块号

### 5.2 文件创建流程

```
appfs_create_file
    ├─ appfs_check_file_exist     ← 检查重名
    ├─ 遍历 dirinfo 找空槽位 (block_inx == 0)
    │   ├─ appfs_find_set_blocks  ← 分配连续块（size > 0 时）
    │   ├─ 填充 dir_info 条目
    │   └─ 写回 dirinfo 块
    └─ 返回
```

### 5.3 文件读写流程

**写流程** (`appfs_write_file`):
1. 通过 `appfs_find_file_by_name` 定位文件 → 获取 `dir_info_t`
2. 计算需要写入的块范围：`[offset, offset+size)`
3. 逐块写入：
   - 若非整块写：先读出旧块到 `buf` → 修改目标区域 → 擦除并写回
   - 若整块写：直接擦除并写入（跳过读）

**读流程** (`appfs_read_file`):
1. 定位文件 → 获取 `dir_info_t`
2. 计算需要读取的块范围
3. 逐块读出，拷贝目标区域到用户缓冲区

### 5.4 文件大小调整

appfs 不支持原地扩容/缩容。调整文件大小时：

1. 释放旧块（在位图中标记为空闲）
2. 分配新大小的连续块
3. 更新 dir_info 中的 `block_inx` 和 `size`

**注意**：此操作会丢失原有数据，类似于 `truncate` + 重新预分配。

### 5.5 碎片整理 (`appfs_arrange_files`)

采用 **紧凑压缩** 策略：

1. 从头扫描位图，跟踪第一个空闲块位置 (`last_idle_block`)
2. 继续扫描，每遇到一个已用块，将其所属文件整体移动到 `last_idle_block`
3. 更新 `last_idle_block` 指向文件尾块之后
4. 重复直到扫描完毕

```
扫描方向 →
[■■□■■□■■■]
    ↑   ↑
   空闲  已用→移动
```

**风险**：源和目标区域可能重叠，`appfs_move_file_to_block` 使用递增拷贝可能导致数据损坏。

## 6. 两层使用模式

### 6.1 Tiny 模式 (`CONFIG_VFS_APPFS=n`)

- 仅包含 `appfs_tiny.c` 中的查询函数
- 无写入/创建/删除能力
- 适合 Bootloader 等只需读取 flash 上预置数据的场景
- `fs_info_t` 仅包含 `save` 字段，不需要工作缓冲区

### 6.2 完整 VFS 模式 (`CONFIG_VFS_APPFS=y`)

- 通过 `appfs_vfs.c` 注册为 VFS 文件系统类型 "appfs"
- 使用 `vfs_mount("/app", "appfs", "flash0")` 挂载
- 完整的 POSIX 风格接口：open/read/write/close/readdir/lseek/stat/...

挂载时自动检测未格式化的 Flash 并自动格式化。

## 7. IOCTL 命令

| 命令 | 说明 |
|------|------|
| `APPFS_IOC_GET_FILE_ADDR` | 获取文件在 Flash 中的绝对地址，用于 XIP 就地执行 |
| `APPFS_IOC_ARRANGE_FILES` | 触发碎片整理 (`appfs_arrange_files`) |

## 8. 限制与假设

1. **扁平命名空间**：不支持子目录，`mkdir`/`rmdir` 返回 `-ENOTSUP`
2. **写前必须预分配**：写入前需通过 `ftruncate` 预分配文件大小，写入超出范围返回 `-ENOSPC`
3. **无磨损均衡**：超级块和位图区域可能成为磨损热点
4. **非原子操作**：跨块操作中途失败会导致文件系统不一致
5. **单线程访问**：Flash 写入路径无锁，依赖 blkdev 层的 `dev->lock` 保证块级互斥
6. **resize 丢失数据**：调整文件大小时会丢弃所有原有数据
7. **最大文件名**：51 字符（`APPFS_FILE_NAME_MAX - 1`）
