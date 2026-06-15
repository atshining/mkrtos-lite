# VFS 虚拟文件系统设计文档

## 1. 概述

VFS（Virtual File System）是 MKRTOS-Lite 的虚拟文件系统层，提供统一的文件和设备访问接口。设计原则：

- **无 inode**：不引入 inode 概念，直接基于路径名逐级匹配
- **无软/硬链接**：简化设计，`stat.st_nlink` 始终为 1
- **挂载支持**：支持挂载不同类型的文件系统和设备驱动
- **精炼低开销**：框架静态开销约 300 字节，动态按需分配
- **复用现有模式**：挂载点管理模仿 `chardev_register/find` 的注册-查找模式

## 2. 架构

```
用户程序 (syscall)
    │
    ▼
系统调用层 (syscalls.c)
    │
    ▼
┌─────────────────────────────────────┐
│          VFS 核心层 (vfs.c)          │
│  ┌──────────┐  ┌──────────────────┐ │
│  │ 路径解析  │  │  挂载管理         │ │
│  │ (lookup) │  │  (mount/umount)   │ │
│  └──────────┘  └──────────────────┘ │
│  ┌──────────────────────────────────┐│
│  │       文件操作分发                ││
│  │  open/close/read/write/readdir   ││
│  │  lseek/ioctl/stat/mkdir/rmdir    ││
│  │  unlink/rename                   ││
│  └──────────────────────────────────┘│
└─────────────────────────────────────┘
    │                    │
    ▼                    ▼
┌─────────┐  ┌──────────────────────┐
│ fdtable │  │    文件系统实现        │
│ (fd表)  │  ├──────────┬───────────┤
└─────────┘  │  devfs   │   ramfs   │
             └──────────┴───────────┘
```

### 2.1 挂载模型

```
/                    ← ramfs（根文件系统）
├── dev/
│   └── uart0        ← devfs 挂载点，自动暴露 chardev
├── test_file.txt    ← ramfs 普通文件
└── a/
    └── b/
        └── c/       ← 嵌套目录
```

## 3. 核心数据结构

### 3.1 文件系统操作接口 (`vfs_fs_ops_t`)

每个文件系统类型实现一套操作接口：

```c
typedef struct vfs_fs_ops {
    int (*open)(void *fs_priv, vfs_node_t *node, vfs_file_t *file, int flags);
    int (*close)(void *fs_priv, vfs_file_t *file);
    ssize_t (*read)(void *fs_priv, vfs_file_t *file, uint8_t *buf, size_t len);
    ssize_t (*write)(void *fs_priv, vfs_file_t *file, const uint8_t *buf, size_t len);
    int (*readdir)(void *fs_priv, vfs_file_t *file, vfs_dirent_t *dirent);
    off_t (*lseek)(void *fs_priv, vfs_file_t *file, off_t offset, int whence);
    int (*ioctl)(void *fs_priv, vfs_file_t *file, int cmd, void *arg);
    int (*stat)(void *fs_priv, vfs_node_t *node, struct stat *buf);
    int (*mkdir)(void *fs_priv, vfs_node_t *parent, const char *name);
    int (*rmdir)(void *fs_priv, vfs_node_t *parent, const char *name);
    int (*unlink)(void *fs_priv, vfs_node_t *parent, const char *name);
    int (*rename)(void *fs_priv, vfs_node_t *old_parent, const char *old_name,
                  vfs_node_t *new_parent, const char *new_name);
    vfs_node_t *(*lookup)(void *fs_priv, vfs_node_t *parent, const char *name);
    vfs_node_t *(*create)(void *fs_priv, vfs_node_t *parent, const char *name, int type);
    int (*root_init)(void *fs_priv, vfs_node_t *root);
    void (*release_node)(void *fs_priv, vfs_node_t *node);
} vfs_fs_ops_t;
```

### 3.2 文件系统类型 (`vfs_type_t`)

```c
typedef struct vfs_type {
    slist_head_t node;          // 全局 fs_type 链表
    const char *name;           // 如 "devfs", "ramfs"
    const vfs_fs_ops_t *ops;    // 操作接口
} vfs_type_t;
```

### 3.3 挂载点 (`vfs_mount_t`)

```c
typedef struct vfs_mount {
    slist_head_t node;          // 全局挂载链表
    char path[64];              // 挂载路径 (如 "/dev")
    vfs_type_t *fs_type;        // 文件系统类型
    vfs_node_t *root;           // 文件系统根节点
    void *priv;                 // 文件系统私有数据
    int flags;                  // 挂载标志 (MS_RDONLY)
} vfs_mount_t;
```

### 3.4 VFS 节点 (`vfs_node_t`)

```c
typedef struct vfs_node {
    slist_head_t node;          // 兄弟节点链表 (ramfs 目录管理)
    const char *name;           // 节点名称 (仅文件名，不含路径)
    int type;                   // VFS_NODE_FILE / VFS_NODE_DIR / VFS_NODE_CHARDEV
    void *priv;                 // 文件系统私有数据
    const vfs_fs_ops_t *ops;    // 所属文件系统操作
    void *fs_priv;              // 文件系统挂载私有数据
    ref_counter_t ref;          // 引用计数
    spinlock_t lock;            // 节点锁
} vfs_node_t;
```

### 3.5 文件对象 (`vfs_file_t`)

```c
typedef struct vfs_file {
    vfs_node_t *node;           // 关联的节点
    int flags;                  // 打开标志 (O_RDONLY / O_WRONLY / O_RDWR 等)
    off_t pos;                  // 当前读写位置
    void *priv;                 // 文件系统私有数据
    ref_counter_t ref;          // 引用计数
    spinlock_t lock;            // 文件锁
} vfs_file_t;
```

### 3.6 文件描述符表 (`vfs_fdtable_t`)

```c
#define VFS_FD_MAX 16           // Kconfig 可配置

typedef struct vfs_fdtable {
    vfs_file_t *fds[VFS_FD_MAX]; // fd → 文件对象映射
    spinlock_t lock;             // 并发保护
} vfs_fdtable_t;
```

`vfs_fdtable_t` 嵌入在 `task_t` 中，每个任务拥有独立的 fd 表。

## 4. 路径解析算法

### 4.1 规范化

`path_normalize()` 对路径做预处理：
- 去除重复斜杠：`//a//b` → `/a/b`
- 解析 `.`（当前目录，跳过）
- 解析 `..`（父目录，弹出栈，不越过根）
- 示例：`/a/b/../c/./d/` → `/a/c/d`

### 4.2 挂载点匹配

`vfs_find_mount_by_path()` 遍历全局挂载链表，最长前缀匹配：

```
路径 "/dev/uart0"：
  检查 "/"   → 前缀匹配 (len=1) ✓
  检查 "/dev" → 前缀匹配 (len=4) ✓，更长 → 选中
  结果：挂载点 "/dev"
```

根挂载点 `"/"`（mlen==1）匹配所有以 `"/"` 开头的路径。

### 4.3 逐级查找

从挂载点 root 开始，逐级调用 `fs_ops->lookup()`：

```
查找 "/a/b/c.txt"：
  挂载点 "/" → root
  lookup(root, "a")    → /a 节点
  lookup(/a,   "b")    → /a/b 节点
  lookup(/a/b, "c.txt") → /a/b/c.txt 节点
```

## 5. 文件系统实现

### 5.1 devfs（设备文件系统）

将 `chardev` 字符设备暴露为 `/dev/*` 节点。

**特点**：
- 动态 lookup：`devfs_lookup()` 内部调用 `chardev_find(name)` 查找设备
- `chardev` 代码零改动，注册设备自动在 `/dev` 下可见
- 只读文件系统：不支持创建/删除/重命名
- `open/read/write/ioctl` 透传调用 `chardev_read/write/ioctl`

**用法**：
```c
int fd = vfs_open("/dev/uart0", O_RDWR);
vfs_write(fd, data, len);
vfs_read(fd, buf, len);
vfs_close(fd);
```

### 5.2 ramfs（RAM 文件系统）

极简 RAM 文件系统，基于 `kmem_alloc` + `slist` 实现。

**数据结构**：
```c
// 文件数据
typedef struct {
    uint8_t *data;      // 文件内容缓冲区
    size_t size;        // 当前大小
    size_t capacity;    // 已分配容量
} ramfs_file_data_t;

// 目录数据
typedef struct {
    slist_head_t children;  // 子节点链表
} ramfs_dir_data_t;
```

**特点**：
- 每个目录用 `slist_head_t` 管理子节点
- 文件数据按需分配，翻倍扩容策略
- 支持完整的 CRUD 操作：文件/目录创建、读写、删除、重命名
- 目录支持 `readdir` 遍历
- 引用计数管理节点生命周期

**扩容策略**：
- 初始分配 64 字节
- 每次扩容翻倍：64 → 128 → 256 → ...
- 大文件减少重分配次数

## 6. 引用计数与生命周期

节点使用引用计数管理生命周期：

```
创建时：ref = 1 (节点自身) + 1 (父目录引用) = 2
open 时：ref 不变（通过 vfs_file_t 访问）
close 时：ref → 1（仅目录引用）
unlink 时：从目录摘除，ref → 0 → 释放节点和数据
```

关键规则：
- 父目录通过 `vfs_node_ref_inc` 持有子节点引用
- `release_node` 先调用 `slist_del` 从父目录链表摘除
- 目录释放时迭代处理所有子节点，避免深层嵌套栈溢出

## 7. 文件操作标志

在 `fcntl.h` 中定义：

| 标志 | 值 | 说明 |
|------|-----|------|
| `O_RDONLY` | 0 | 只读 |
| `O_WRONLY` | 1 | 只写 |
| `O_RDWR` | 2 | 读写 |
| `O_CREAT` | 0100 | 不存在则创建 |
| `O_EXCL` | 0200 | 与 O_CREAT 联用，存在则失败 |
| `O_TRUNC` | 01000 | 打开时截断 |
| `O_APPEND` | 02000 | 追加模式 |
| `O_DIRECTORY` | 0200000 | 必须是目录 |
| `O_NONBLOCK` | 04000 | 非阻塞 |

## 8. 线程安全

| 资源 | 保护机制 | 说明 |
|------|----------|------|
| `vfs_type` 全局链表 | `spinlock_t` | 注册/查找 |
| `vfs_mount` 全局链表 | `spinlock_t` | 挂载/路径解析 |
| `vfs_fdtable` (per-task) | `spinlock_t` | fd 分配/读取 |
| `vfs_file_t` | `spinlock_t` | read/write/lseek 位置保护 |
| `vfs_node_t` | `spinlock_t` | 引用计数和释放保护 |

## 9. 系统调用映射

`syscalls.c` 中的文件操作系统调用：

| 调用号 | 函数 | VFS 接口 |
|--------|------|----------|
| 1 (OPEN) | `sys_open` | `vfs_open(path, flags)` |
| 2 (CLOSE) | `sys_close` | `vfs_close(fd)` |
| 3 (READ) | `sys_read` | `vfs_read(fd, buf, len)` |
| 4 (WRITE) | `sys_write` | `vfs_write(fd, buf, len)` |
| 5 (LSEEK) | `sys_lseek` | `vfs_lseek(fd, offset, whence)` |
| 6 (IOCTL) | `sys_ioctl` | `vfs_ioctl(fd, cmd, arg)` |
| 7 (STAT) | `sys_stat` | `vfs_stat(path, buf)` |
| 8 (FSTAT) | `sys_fstat` | `vfs_fstat(fd, buf)` |
| 9 (LSTAT) | `sys_lstat` | `vfs_stat(path, buf)` |
| 10 (MKDIR) | `sys_mkdir` | `vfs_mkdir(path)` |
| 11 (RMDIR) | `sys_rmdir` | `vfs_rmdir(path)` |
| 12 (UNLINK) | `sys_unlink` | `vfs_unlink(path)` |
| 13 (RENAME) | `sys_rename` | `vfs_rename(old, new)` |

## 10. 配置选项

在 `Kconfig` 中配置：

```
config VFS             # 启用 VFS（默认 y）
config VFS_DEVFS       # 启用 devfs（默认 y）
config VFS_RAMFS       # 启用 ramfs（默认 y）
config VFS_FD_MAX      # 每任务最大 fd 数（默认 16）
config VFS_NAME_MAX    # 最大文件名长度（默认 52）
```

## 11. 初始化流程

```
INIT_MEM (105)     → kmem_init()        堆初始化
INIT_HIGH_HAD (103)→ uart_init()        chardev 注册
INIT_STAGE1 (108)  → vfs_system_init()
                       ├── vfs_init()         核心初始化
                       ├── devfs_init()       注册 devfs 类型
                       ├── ramfs_init()       注册 ramfs 类型
                       ├── vfs_mount("/", ramfs)
                       └── vfs_mount("/dev", devfs)
INIT_STAGE2 (109)  → 测试运行（idle 线程）
```

## 12. 内存开销

| 结构体 | 大小 (32-bit) | 说明 |
|--------|---------------|------|
| `vfs_type_t` | 12 B | 静态定义，编译时确定 |
| `vfs_mount_t` | ~96 B | 动态分配，每挂载点一个 |
| `vfs_node_t` | ~36 B | 动态分配，每文件/目录一个 |
| `vfs_file_t` | ~24 B | 动态分配，每打开文件一个 |
| `vfs_fdtable_t` | 68 B | 嵌入 task_t，每任务一个 |

框架静态开销约 300 字节，动态开销按需分配。

## 13. 文件清单

| 文件 | 职责 |
|------|------|
| `inc/fs/vfs.h` | 核心数据结构定义和 API 声明 |
| `inc/fs/devfs.h` | devfs 接口声明 |
| `inc/fs/ramfs.h` | ramfs 接口声明 |
| `src/fs/vfs.c` | VFS 核心：路径解析、挂载管理、文件操作分发 |
| `src/fs/fdtable.c` | 文件描述符表管理 |
| `src/fs/devfs.c` | devfs 设备文件系统实现 |
| `src/fs/ramfs.c` | ramfs RAM 文件系统实现 |
| `src/fs/fs_init.c` | VFS 子系统初始化 |
| `test/test_vfs.c` | VFS 测试套件（35 个测试用例） |

## 14. 如何添加新的文件系统

1. 实现 `vfs_fs_ops_t` 接口
2. 定义 `vfs_type_t` 实例
3. 在初始化时调用 `vfs_register_fs_type()` 注册
4. 调用 `vfs_mount()` 挂载

示例（参考 `devfs.c` 和 `ramfs.c`）：

```c
// 1. 实现操作接口
static const vfs_fs_ops_t myfs_ops = {
    .open    = myfs_open,
    .close   = myfs_close,
    .read    = myfs_read,
    .write   = myfs_write,
    .lookup  = myfs_lookup,
    .create  = myfs_create,
    .root_init = myfs_root_init,
    // ... 其他回调
};

// 2. 定义文件系统类型
static vfs_type_t myfs_type = {
    .name = "myfs",
    .ops  = &myfs_ops,
};

// 3. 初始化时注册并挂载
int myfs_init(void) {
    vfs_register_fs_type(&myfs_type);
    vfs_mount("/mnt/myfs", &myfs_type, priv_data, 0);
    return 0;
}
```
