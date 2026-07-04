# 内核模块动态加载 — 设计文档

## 概述

MKRTOS-Lite 支持运行时动态加载内核模块。模块编译为 PIE (Position-Independent Executable)，通过 R9 寄存器和自动生成的 stub 桩间接调用内核函数。`.text` 段走 Flash XIP，仅 `.data`/`.bss` 占用 RAM。

## 架构

```
Flash (XIP, 只读)                     RAM (加载时分配)
┌─────────────────────┐             ┌──────────────────────────┐
│ stub: ldr pc,[r9,#N]│ ◄── R9 ─── │ import[0..N]: 函数指针     │
│ .text 模块代码        │             │ GOT: 字符串/数据指针        │
│ .rodata 字符串        │             │ .data (初始化数据)         │
│ .rel 重定位表          │             │ .bss (零初始化)            │
└─────────────────────┘             └──────────────────────────┘
  BL stub (Flash 内部, ±16MB 范围)
```

### 调用链

```
模块 C 代码: mk_printk("hello")
  → 编译器生成: bl __stub_mk_printk     (Flash 内部, BL 可到达)
  → stub 代码:  ldr pc, [r9, #offset]   (从 RAM import table 加载地址)
  → 跳转到:      内核 mk_printk          (执行并返回)
```

### 数据访问

```
模块 C 代码: int x = global_var;
  → 编译器生成: ldr r3, [pc, #lit]     (加载 GOT offset 字面量)
  → ldr.w r3, [r9, r3]               (通过 R9 + offset 加载 GOT 条目)
  → GOT 条目: 指向 .data 中的实际变量 (R_ARM_RELATIVE 在加载时修正)
```

## 编译流程

```mermaid
graph LR
    A[mkrtos.elf] -->|gen_stubs.py| B[stub.S]
    B -->|+ hello.c| C[hello.elf]
    C -->|objcopy| D[hello.bin]
    D -->|module_pack.py| E[hello.mod]
    E -->|appfs_pack| F[kernel.img]
```

### 编译选项

```
CFLAGS:  -fPIC -fPIE -fpic -fpie -msingle-pic-base
         -mno-pic-data-is-text-relative -mthumb -nostdlib -ffreestanding
LDFLAGS: -pie --emit-relocs --unresolved-symbols=ignore-all
         -no-dynamic-linker -nostdlib -T module.lds
```

### gen_stubs.py

内核编译完成后自动运行，从 `exportSym` section 读取所有导出符号，按字母序生成 stub 汇编文件：

```asm
.section .text.stubs.mk_printk, "ax", %progbits
__stub_mk_printk:
    ldr pc, [r9, #64]         @ 从 import[16] 加载函数地址并直接跳转
.global mk_printk
.set mk_printk, __stub_mk_printk   @ 别名: C 代码正常调用 mk_printk(...)
```

关键设计：
- **ldr pc, [r9, #N]**: 单指令尾调用，不破坏 r0-r3（参数透传），不碰栈（varargs 安全）
- **.set 别名**: 让链接器将 `mk_printk` 解析为本地 stub，C 代码无需任何宏或 wrapper
- **独立 section**: 每个 stub 在 `.text.stubs.<name>` section 中，`--gc-section` 移除未使用桩

## 加载流程

对标 Linux 的 `load_module()` 管线：

### 1. layout_and_allocate

- 从 AppFS 读取 `.mod` 文件，校验 magic `MKRMOD.` 和 vermagic
- text_base = Flash 地址（XIP 执行）
- ram_base = `mk_kmem_alloc(data_size + bss_size)` 分配 RAM
- 拷贝 .data 从 Flash → RAM，清零 .bss

### 2. apply_relocations

- 处理 `.rel.dyn` 中的 `R_ARM_RELATIVE` 重定位
- 将 GOT 条目从链接时偏移修正为运行时地址
- `*target = val + text_off`（代码引用）或 `val + ram_off`（数据引用）

### 3. simplify_symbols

- 填充 import table: `import[i] = g_symtab[i].addr`
- `g_symtab` 在系统初始化时从 `exportSym` section 构建并排序

### 4. complete_formation

- 将模块加入全局 `mod_list` 链表

### 5. do_init_module

- 通过 `call_with_r9(init_fn, ram_base)` 调用模块的 init 函数
- `call_with_r9`: 保存/设置 R9 → 调用 init → 恢复 R9
- init 成功 → state = LIVE

## 内存布局

### .mod 文件

```
┌──────────────────────┐
│ header (128 bytes)   │  magic, name, version, sizes, offsets
├──────────────────────┤
│ name_table           │  [count] [entries] [string_pool]
├──────────────────────┤
│ .text + .rodata      │  Flash XIP
│   stub functions     │
│   module code        │
│   .rel relocation    │
├──────────────────────┤
│ .data initial image  │  → copied to RAM
│   import table       │
│   GOT                │
│   .data              │
└──────────────────────┘
```

### RAM 布局

```
ram_base (R9 →)
  ┌──────────────────────┐
  │ import table         │  129 × 4 bytes = 516 bytes
  │  import[0] = memcmp  │
  │  import[1] = memcpy  │
  │  ...                 │
  │  import[N] = ...     │
  ├──────────────────────┤
  │ GOT                  │  数据指针 (R_ARM_RELATIVE 修正)
  ├──────────────────────┤
  │ .data                │  已初始化数据
  ├──────────────────────┤
  │ .bss                 │  零初始化
  └──────────────────────┘
```

## 数据结构

### mk_module_header_t (128 bytes)

```c
typedef struct {
    char     magic[8];           // "MKRMOD."
    char     name[32];           // 模块名
    uint32_t version;            // vermagic (匹配 MKRTOS_VERSION_NUM)
    uint32_t text_size;          // .text + .rodata (Flash XIP)
    uint32_t data_size;          // .data 含 import table + GOT (RAM)
    uint32_t bss_size;           // .bss (RAM, zeroed)
    uint32_t name_table_size;    // name_table 字节数
    uint32_t text_offset;        // text 在文件中的偏移
    uint32_t data_offset;        // data 在文件中的偏移
    uint32_t got_start, got_end; // GOT 边界 (相对 data_start)
    uint32_t rel_start, rel_end; // .rel 边界 (相对 text_start)
    uint32_t text_start;         // text VMA 标识值
    uint32_t data_start;         // data VMA 标识值
    uint32_t init_off;           // init(void) 偏移 (相对 text)
    uint32_t exit_off;           // exit(void) 偏移
    uint32_t reserved[7];        // 对齐到 128 字节
} mk_module_header_t;
```

### mk_module_t (运行时)

```c
typedef struct mk_module {
    mk_slist_head_t       node;       // 全局 mod_list
    char                  name[32];
    const void           *text_base;  // Flash XIP 基址
    void                 *ram_base;   // RAM data 基址 (import table)
    size_t                ram_size;
    mk_ref_counter_t      ref;
    void                (*exit_fn)(void);
    enum mk_module_state  state;      // UNFORMED/COMING/LIVE/GOING
} mk_module_t;
```

### 状态机

```
UNFORMED → COMING → LIVE → GOING → (释放)
              ↑       |        |
              └───────┴────────┘
               (失败回滚或卸载)
```

- **COMING**: 加载中, `mk_module_get` 拒绝
- **LIVE**: 正常运行, 可被引用
- **GOING**: 卸载中, `mk_module_get` 拒绝, ref>0 返回 -EBUSY

## Shell 命令

| 命令 | 功能 |
|------|------|
| `insmod <name>` | 从 `/app/<name>.mod` 加载模块 |
| `rmmod <name>` | 卸载模块 (ref>0 返回 -EBUSY) |
| `lsmod` | 列出所有已加载模块及状态 |

## 符号导出

使用 linker section 技巧，对标 Linux `ksymtab`：

```c
// export_sym.h
#define MK_EXPORT_SYMBOL(sym) \
    static const mk_export_sym_t __export_##sym \
    __attribute__((used, section("exportSym"))) = { #sym, (void *)&sym }

// 使用
MK_EXPORT_SYMBOL(mk_printk);
MK_EXPORT_SYMBOL(mk_chardev_register);
```

链接脚本中：
```ld
_export_sym_start = .;
KEEP(*(exportSym))
_export_sym_end = .;
```

初始化时排序为 `g_symtab[]` 数组，`mk_find_symbol()` 二分查找 O(log N)。

## 模块开发

### 最小模块

```c
// hello.c
#include <printk.h>

__attribute__((used)) static int hello_init(void) {
    mk_printk("Hello XIP module!\n");
    return 0;
}

__attribute__((used)) static void hello_exit(void) {
    mk_printk("Goodbye!\n");
}
```

无需手写 stub，`gen_stubs.py` 在内核编译后自动生成。C 代码直接 `#include` 内核头文件，正常调用。

### CMakeLists.txt 模板

```cmake
set(MOD_NAME mymod)
add_executable(${MOD_NAME}.elf mymod.c ${CMAKE_BINARY_DIR}/generated/stub.S)
add_dependencies(${MOD_NAME}.elf gen_module_stubs)
target_compile_options(${MOD_NAME}.elf PRIVATE
    -fPIC -fPIE -fpic -fpie -msingle-pic-base
    -mno-pic-data-is-text-relative -mthumb -nostdlib -ffreestanding)
target_link_options(${MOD_NAME}.elf PRIVATE
    -pie --emit-relocs --unresolved-symbols=ignore-all -nostdlib
    -T ${CMAKE_CURRENT_SOURCE_DIR}/../module.lds)
```

## 关键文件

| 文件 | 作用 |
|------|------|
| `mkrtos_knl/src/knl/module.c` | 核心加载器 (~550 行) |
| `mkrtos_knl/inc/knl/module.h` | 数据结构 + API |
| `mkrtos_knl/inc/knl/export_sym.h` | MK_EXPORT_SYMBOL 宏 |
| `mkrtos_knl/src/shell/module_cmd.c` | insmod/rmmod/lsmod |
| `mkrtos_modules/module.lds` | 模块链接脚本 |
| `mkrtos_tool/module_pack/module_pack.py` | ELF → .mod 打包 |
| `mkrtos_tool/module_pack/gen_stubs.py` | stub.S 自动生成 |
| `mkrtos_modules/demo_hello/` | 示例模块 |
| `mkrtos_modules/demo_test/` | 综合测试 (30 项) |

## 测试结果

```
=== Module Test Suite (XIP) ===
[1] kmem...... ok
[2] mutex..... ok
[3] sem....... ok
[4] condvar... ok
[5] rwlock.... ok
[6] mq........ ok
[7] timer..... ok
[8] chardev... ok
[9] thread.... ok
[10] vfs...... ok
=== 30 pass, 0 fail ===
```

## 技术债务

1. import table 硬编码 256 槽位，每模块浪费 ~500 bytes RAM
2. name_table 为 `#if 0` 预留，尚未实现非 XIP 模式
3. 模块间依赖未解析，加载顺序需手动管理
4. 模块参数 (对标 `module_param`) 未实现
