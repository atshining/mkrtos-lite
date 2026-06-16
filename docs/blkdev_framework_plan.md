# blkdev 块设备驱动框架设计方案

## 1. 设计目标

在现有 mkrtos-lite 内核上实现精炼的块设备驱动框架，支持：
- 精简内存占用，适合 MCU 场景
- `/dev` 目录下可见（扩展 devfs）
- Flash 分区支持
- LittleFS 以挂载方式接入，挂载时传入设备路径即可
- 无页面缓存（按原样透传，LittleFS 自行管理缓存）
- 临界区保护（自旋锁）

## 2. 核心数据结构

### 2.1 blkdev_ops_t — 块设备操作接口

```c
// 文件: mkrtos_knl/inc/knl/blkdev.h

typedef struct blkdev_ops {
    int (*read)(void *priv, uint32_t block, uint32_t off,
                void *buf, uint32_t size);           // 读块
    int (*write)(void *priv, uint32_t block, uint32_t off,
                 const void *buf, uint32_t size);    // 写块 (需先擦除)
    int (*erase)(void *priv, uint32_t block);        // 擦除块
    int (*sync)(void *priv);                         // 同步
    int (*ioctl)(void *priv, int cmd, void *arg);    // 控制命令
} blkdev_ops_t;
```

操作语义：
- `read`：从 `block` 偏移 `off` 处读取 `size` 字节到 `buf`
- `write`：向 `block` 偏移 `off` 处写入 `size` 字节（块必须已被擦除）
- `erase`：擦除整个 `block`
- `sync`：确保写入持久化
- `ioctl`：设备特定控制（如获取 Flash 几何信息）

### 2.2 blkdev_t — 块设备描述符

```c
typedef struct blkdev {
    slist_head_t node;           // 全局链表节点
    const char *name;            // 设备名称，如 "flash0", "sdcard0"
    void *priv;                  // 硬件私有数据
    const blkdev_ops_t *ops;     // 操作接口
    uint32_t block_size;         // 块大小 (最小擦除单元)
    uint32_t block_count;        // 块总数
    uint32_t read_size;          // 最小读单元 (字节)
    uint32_t write_size;         // 最小写单元 (字节)
    spinlock_t lock;             // 设备自旋锁
} blkdev_t;
```

内存估算：`blkdev_t` 约 48~64 字节（slist_head_t 8B + 3指针 12B + 4×uint32 16B + spinlock 4B + 对齐 ≈ 56B）。

### 2.3 blkdev_partition_t — Flash 分区

```c
typedef struct blkdev_partition {
    blkdev_t blkdev;            // 子设备（可直接转型为 blkdev_t*）
    blkdev_t *parent;           // 父设备指针
    uint32_t start_block;       // 分区起始块号（相对父设备）
} blkdev_partition_t;
```

分区的 `block_count` 覆盖父设备的值，所有块操作将 `block` 加上 `start_block` 后转发给父设备。无额外缓冲区，纯地址转换。

## 3. blkdev 框架 API

```c
// 注册/查找
int blkdev_register(blkdev_t *dev);
blkdev_t *blkdev_find(const char *name);

// 基本操作（带锁）
int blkdev_read(blkdev_t *dev, uint32_t block, uint32_t off,
                void *buf, uint32_t size);
int blkdev_write(blkdev_t *dev, uint32_t block, uint32_t off,
                 const void *buf, uint32_t size);
int blkdev_erase(blkdev_t *dev, uint32_t block);
int blkdev_sync(blkdev_t *dev);
int blkdev_ioctl(blkdev_t *dev, int cmd, void *arg);

// 分区
int blkdev_partition_create(blkdev_t *parent, const char *name,
                             uint32_t start_block, uint32_t block_count,
                             blkdev_partition_t *part);

// 遍历
blkdev_t *blkdev_first(void);
blkdev_t *blkdev_next(blkdev_t *dev);
```

## 4. LittleFS 挂载 — 设备路径驱动

### 核心思路

LittleFS 挂载时调用者只需传入设备路径（如 `"/dev/flash0"`），底层自动：
1. 通过 `blkdev_find()` 解析设备名称 → 获取 `blkdev_t*`
2. 用 blkdev 的几何信息（block_size, block_count 等）构建 `lfs_config`
3. 自动分配 read/prog/lookahead 缓冲区
4. 将 blkdev 的 ops 映射为 lfs_config 的回调

**调用者完全不需要接触 `lfs_config`。**

### 新增挂载 API

```c
// 文件: mkrtos_knl/inc/fs/littlefs_vfs.h

/**
 * @brief 挂载 LittleFS 到指定块设备（通用入口）
 *
 * 调用者只需提供挂载路径和设备名称，底层自动解析设备并构建 lfs_config。
 * 若设备未格式化，自动执行 lfs_format 后重试挂载。
 *
 * @param mount_path   VFS 挂载路径（如 "/data"）
 * @param blkdev_name  块设备名称（如 "flash0"）
 * @return int 0 成功，负值失败
 */
int littlefs_mount(const char *mount_path, const char *blkdev_name);
```

### 内部实现流程

```
littlefs_mount("/data", "flash0")
  │
  ├─ 1. blkdev_find("flash0") → blkdev_t*
  │
  ├─ 2. 从 blkdev 读取几何信息：
  │      block_size  = blkdev->block_size
  │      block_count = blkdev->block_count
  │      read_size   = blkdev->read_size
  │      prog_size   = blkdev->write_size
  │
  ├─ 3. 分配缓冲区（kmem_alloc）：
  │      read_buffer      = cache_size
  │      prog_buffer      = cache_size
  │      lookahead_buffer = 16
  │
  ├─ 4. 构建 lfs_config，将 blkdev_ops 映射为 lfs 回调：
  │      cfg.read   → blkdev_read_cb
  │      cfg.prog   → blkdev_write_cb
  │      cfg.erase  → blkdev_erase_cb
  │      cfg.sync   → blkdev_sync_cb
  │      cfg.context → blkdev（直接传 blkdev 指针）
  │      cfg.lock   → blkdev_lock_cb   (若 LFS_THREADSAFE)
  │      cfg.unlock → blkdev_unlock_cb (若 LFS_THREADSAFE)
  │
  ├─ 5. 调用 littlefs_mount_with_config(mount_path, &cfg, NULL)
  │
  └─ 6. 返回
```

### lfs_config 回调桥接（内部实现，在 littlefs_vfs.c 中）

```c
// read 回调：lfs_block + lfs_off → blkdev_read
static int blkdev_read_cb(const struct lfs_config *c, lfs_block_t block,
                          lfs_off_t off, void *buffer, lfs_size_t size)
{
    blkdev_t *dev = (blkdev_t *)c->context;
    return blkdev_read(dev, (uint32_t)block, (uint32_t)off, buffer, (uint32_t)size);
}

// prog 回调：lfs_block + lfs_off → blkdev_write
static int blkdev_write_cb(const struct lfs_config *c, lfs_block_t block,
                           lfs_off_t off, const void *buffer, lfs_size_t size)
{
    blkdev_t *dev = (blkdev_t *)c->context;
    return blkdev_write(dev, (uint32_t)block, (uint32_t)off, buffer, (uint32_t)size);
}

// erase 回调
static int blkdev_erase_cb(const struct lfs_config *c, lfs_block_t block)
{
    blkdev_t *dev = (blkdev_t *)c->context;
    return blkdev_erase(dev, (uint32_t)block);
}

// sync 回调
static int blkdev_sync_cb(const struct lfs_config *c)
{
    blkdev_t *dev = (blkdev_t *)c->context;
    return blkdev_sync(dev);
}
```

桥接回调直接内联在 `littlefs_vfs.c` 中，无需独立文件 — `blkdev_lfs.h/c` 不再需要。

### 与原有 `littlefs_mount_with_config` 的关系

保留 `littlefs_mount_with_config()` 用于需要自定义 `lfs_config` 的高级场景（如 RAM 块设备测试）。
保留 `littlefs_create_mount()` 用于 RAM 块设备快速测试。
新的 `littlefs_mount()` 是面向 blkdev 的通用便捷入口。

## 5. devfs 扩展

### 当前状态
devfs 仅桥接 `chardev_t` → VFS。`chardev_list` 是全局链表。

### 修改方案
在 `devfs.c` 中新增对 `blkdev` 的支持：

1. **devfs_lookup** — 在 chardev_find 失败后，追加 blkdev_find 查找，找到则创建 VFS_NODE_BLKDEV 节点
2. **devfs_readdir** — 枚举完 chardev 后继续枚举 blkdev
3. **devfs_open** — blkdev 节点仅设置 file->priv（不执行实际 I/O）
4. **devfs_stat** — blkdev 节点返回 `S_IFBLK | 0666` 及设备大小

VFS 节点类型新增 `VFS_NODE_BLKDEV`（在 vfs.h 中）：

```c
enum vfs_node_type {
    VFS_NODE_FILE    = 0,
    VFS_NODE_DIR     = 1,
    VFS_NODE_CHARDEV = 2,
    VFS_NODE_BLKDEV  = 3,   // 新增
};
```

### devfs 对 blkdev 的 read/write 策略

**简化方案**：devfs 中 blkdev 节点仅用于**发现和 ioctl**，read/write 返回 -ENOTSUP。实际块 I/O 由 LittleFS 通过 `lfs_config` 回调直接调用 `blkdev_read/blkdev_write`。这避免了在 VFS 层实现复杂的块寻址语义，也符合 LittleFS 直接操作块设备的设计。

## 6. netduino2 STM32F205RFT6 内部 Flash 驱动

### 硬件背景
- STM32F205RFT6：768KB Flash，120MHz Cortex-M3，基址 0x08000000
- 扇区布局（STM32F2 系列高容量器件）：
  | 扇区 | 地址范围 | 大小 |
  |------|----------|------|
  | 0 | 0x0800_0000 - 0x0800_3FFF | 16 KB |
  | 1 | 0x0800_4000 - 0x0800_7FFF | 16 KB |
  | 2 | 0x0800_8000 - 0x0800_BFFF | 16 KB |
  | 3 | 0x0800_C000 - 0x0800_FFFF | 16 KB |
  | 4 | 0x0801_0000 - 0x0801_FFFF | 64 KB |
  | 5 | 0x0802_0000 - 0x0803_FFFF | 128 KB |
  | 6 | 0x0804_0000 - 0x0805_FFFF | 128 KB |
  | 7 | 0x0806_0000 - 0x0807_FFFF | 128 KB |
  | 8 | 0x0808_0000 - 0x0809_FFFF | 128 KB |
  | 9 | 0x080A_0000 - 0x080B_FFFF | 128 KB |

- 编程：字节/半字/字，解锁 → 编程 → 锁定（使用 `stm32f2xx_flash.h` 中 ST 标准库接口）
- 擦除：扇区擦除（FLASH_EraseSector）或批量擦除
- 关键：Flash 控制器位于 Cortex-M3 系统总线上，写入/擦除期间需等待 BSY 标志清除

### 内存布局规划
```
┌──────────────────────────────────────┐ 0x0800_0000
│  Bootloader (CONFIG_BOOTSTRAP_TEXT_SIZE)   │  ~8KB
├──────────────────────────────────────┤ 0x0800_2000
│  Kernel (CONFIG_KNL_TEXT_SIZE)       │  ~64KB
├──────────────────────────────────────┤ 0x0801_2000
│  ═══ 以上不可用 ═══                    │
│                                      │
│  LittleFS Flash 分区                  │
│  (blkdev "flash0"，起始扇区4，约632KB) │
│                                      │
└──────────────────────────────────────┘ 0x080B_FFFF
```
剩余可用空间：扇区 4 部分 + 扇区 5~9 = 64K + 5×128K - 部分占用 ≈ 632KB。

### 驱动实现策略

**扇区查找函数**：`flash_get_sector(addr)` → 扇区号

**blkdev_ops 实现**：
- `read`：直接 memcpy（Flash 是内存映射的，基址 + block*block_size + off）
- `write`：调用 `FLASH_ProgramWord` 系列函数（需解锁/锁定）
- `erase`：查找扇区号，调用 `FLASH_EraseSector`
- `sync`：ARM DSB + ISB（确保 Flash 写入完成）
- `ioctl`：可选，获取 Flash 几何信息

**文件**：`mkrtos_knl/src/drv/flash_stm32f2xx.c`

**block_size 处理**：统一使用 16KB（最小扇区），大扇区拆分为多个 16KB 块。例如扇区 4（64KB）拆为 4 个块，扇区 5（128KB）拆为 8 个块。擦除时检查是否涉及跨扇区边界。

## 7. 文件清单

| 文件 | 说明 |
|------|------|
| `mkrtos_knl/inc/knl/blkdev.h` | 块设备框架头文件（blkdev_t, blkdev_ops_t, API） |
| `mkrtos_knl/src/knl/blkdev.c` | 块设备框架实现（注册、查找、分区、遍历） |
| `mkrtos_knl/src/drv/flash_stm32f2xx.c` | STM32F2xx 内部 Flash 驱动（netduino2 实例） |

## 8. 修改的文件

| 文件 | 修改内容 |
|------|----------|
| `mkrtos_knl/inc/fs/vfs.h` | 新增 `VFS_NODE_BLKDEV = 3` |
| `mkrtos_knl/src/fs/devfs.c` | 扩展支持 blkdev 发现（lookup→blkdev_find、readdir 追加 blkdev 枚举、stat 返回 S_IFBLK） |
| `mkrtos_knl/inc/fs/littlefs_vfs.h` | 新增 `littlefs_mount(path, blkdev_name)` 通用声明 |
| `mkrtos_knl/src/fs/littlefs_vfs.c` | 实现 `littlefs_mount()`（解析设备名→构建 lfs_config→挂载）及内部 blkdev 桥接回调 |
| `mkrtos_knl/src/fs/fs_init.c` | 调用 `littlefs_mount("/data", "flash0")` 替代 `littlefs_create_mount` |
| `mkrtos_knl/Kconfig` | 新增 `BLKDEV` 和 `CONFIG_DRV_FLASH_STM32F2XX` 配置项 |
| `mkrtos_knl/src/knl/CMakeLists.txt` | 添加 `blkdev.c` 编译 |
| `mkrtos_knl/src/drv/CMakeLists.txt` | 添加 `flash_stm32f2xx.c` 编译 |

> 不再需要独立的 `blkdev_lfs.h/c`，桥接逻辑直接内嵌在 `littlefs_vfs.c` 中，减少文件数量。

## 9. 数据流图

```mermaid
flowchart TD
    A[littlefs_mount /data flash0] --> B[blkdev_find flash0]
    B --> C[读取 blkdev 几何信息]
    C --> D[分配缓冲区 + 构建 lfs_config]
    D --> E[lfs_config 回调映射]
    E --> F[blkdev_read write erase sync]
    F --> G{blkdev_t}
    G --> H[物理 Flash 驱动]
    H --> I[STM32F2xx 内部 Flash]
    
    G --> J[blkdev_partition_t]
    J -->|地址转换| G
    
    K[/dev/flash0] --> L[devfs lookup]
    L --> M[blkdev_find]
    M --> G
    
    style A fill:#f96,stroke:#333
    style E fill:#f9f,stroke:#333
    style G fill:#bbf,stroke:#333
    style J fill:#bfb,stroke:#333
```

## 10. 关键设计决策

1. **无页面缓存** — blkdev 层不做任何缓存，完全透传。LittleFS 自带的 read_buffer/prog_buffer 已经提供了块缓存功能。这使框架极简且内存占用最小。

2. **分区实现为包装器** — `blkdev_partition_t` 包含一个 blkdev_t + 父设备指针 + 偏移量。所有操作通过偏移转换后转发。零拷贝，零额外缓冲区。

3. **借用 chardev 的注册模式** — 全局链表 + 按名称查找 + 自旋锁保护。代码风格与现有 chardev 完全一致。

4. **devfs 被动发现** — blkdev 注册后，devfs 在 lookup 时动态发现。与 chardev 机制一致。blkdev 节点仅用于发现和 ioctl，实际块 I/O 由 LittleFS 通过 lfs_config 回调直接调用。

5. **LittleFS 挂载极简化** — `littlefs_mount("/data", "flash0")` 一个调用完成所有工作。底层自动完成设备查找、lfs_config 构建、缓冲区分配。

6. **内部 Flash 的 block_size = 16KB（最小扇区）** — STM32F2xx 扇区大小不均等（16K/64K/128K）。统一 block_size=16KB，大扇区拆分为多个逻辑块。擦除时需处理跨扇区边界情况。
