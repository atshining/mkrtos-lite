# MPU 感知内存分配算法设计文档

## 1. 背景与问题

### 1.1 MPU 保护需求

在 Cortex-M 处理器上，MPU（Memory Protection Unit）可以为不同任务提供内存隔离保护。当任务申请一块内存时，需要用 MPU region 对这块内存进行保护，防止其他任务越权访问。

### 1.2 核心矛盾

应用层申请的内存大小是任意的（如 10KB、6KB、3KB），但 ARMv7-M MPU 的 region 有严格的硬件约束：

| 约束项 | 要求 |
|--------|------|
| Region 大小 | **必须是 2 的幂次**（32B ~ 4GB） |
| 基地址对齐 | **必须对齐到 region 大小** |
| Region 数量 | 硬件仅 **8 个**（Cortex-M3/M4） |
| Sub-Region | region ≥ 256B 时均分 8 等份，可逐份禁用 |

**矛盾**：若申请 10KB 内存，直接分解为 MPU region：
- 无 sub-region：需要 8KB + 2KB = **2 个 region**
- 有 sub-region：可用 1 个 16KB region，启用 5/8 子区域 = **1 个 region**

region 是稀缺资源，我们必须用最少的 region 完整保护任意大小的内存。

### 1.3 设计目标

1. 输入申请大小 + 可用 region 数，返回已保护的内存指针
2. 充分利用 sub-region 功能减少 region 消耗
3. 最小化内存浪费（保护但未使用的字节）和内存碎片

---

## 2. Sub-Region 机制详解

### 2.1 硬件原理

当 region 大小 ≥ 256B 时，ARMv7-M MPU 将 region 均分为 **8 个等份子区域**。RASR 寄存器的 bits [15:8] 为 SRD（Sub-Region Disable）字段，每 bit 控制一个子区域：

```
SRD bit = 0 → 子区域受保护（启用）
SRD bit = 1 → 子区域不受保护（禁用）
```

### 2.2 粒度与约束

| Region 大小 | Sub-Region 大小 | 粒度 |
|-------------|-----------------|------|
| 256B | 32B | 32B |
| 512B | 64B | 64B |
| 1KB | 128B | 128B |
| 4KB | 512B | 512B |
| 16KB | 2KB | 2KB |
| 32KB | 4KB | 4KB |

**关键限制**：sub-region 只能实现 `region_size / 8` 粒度的保护范围调整，无法做到字节级精确。

### 2.3 优化效果

| 场景 | 无 sub-region | 有 sub-region | 节省 |
|------|--------------|--------------|------|
| 10KB, max_regions=1 | 不可能 | 1×32KB, sub 2-4 → 1 region | ∞ |
| 6KB, max_regions=1 | 不可能 | 1×8KB, sub 0-5 → 1 region | ∞ |
| 12KB, max_regions=2 | 8KB+4KB (2 regions) | 1×32KB, sub 2-4 → 1 region | 1 region |
| 4KB+256B, max_regions=2 | 4KB+512B (2 regions) | 1×8KB, sub → 1 region | 1 region |

---

## 3. 算法设计

### 3.1 总体流程

```
mpu_mem_alloc(task, size, attrs, &regions, &count, max_regions)
    │
    ├─ 1. 参数校验 & region slot 可用性检查
    │
    ├─ 2. mpu_search_free_blocks() — 遍历空闲块搜索最佳位置
    │     └─ mpu_decompose_impl(addr, size, max_regions)
    │           ├─ 阶段 1: mpu_try_single() — 单 region 覆盖（含 sub-region）
    │           ├─ 阶段 2: 双 region 拆分（2 的幂次边界 + 中点策略）
    │           └─ 阶段 3: 贪心覆盖（回退方案）
    │
    ├─ 3. kmem_alloc_align(size, region_align) — 实际分配内存
    │
    ├─ 4. TOCTOU 验证 — 比对实际分配地址，重新验证覆盖
    │
    └─ 5. mpu_region_set_batch() — 批量配置硬件 MPU regions
```

### 3.2 核心函数：mpu_try_single

**功能**：判断能否用 **1 个** MPU region 完整覆盖 `[addr, addr+size)`。

**算法**：

```
mpu_try_single(addr, size, out):
    min_pow2 = max(32, align_power_of_2(size))

    for R = min_pow2; R < 4GB; R <<= 1:
        base = ALIGN_DOWN(addr, R)
        if base + R < addr + size: continue   // region 不够大

        if R < 256:
            // 无 sub-region：必须精确对齐
            if addr == base:
                return {base, R, srd=0}
            continue

        // R >= 256：sub-region 可用
        sub_sz = R / 8
        first = (addr - base) / sub_sz
        last  = (addr + size - 1 - base) / sub_sz

        if first <= last && last < 8:
            sr_count = last - first + 1
            enabled_mask = ((1 << sr_count) - 1) << first
            srd = (~enabled_mask) & 0xFF
            return {base, R, srd}

    return FAIL
```

**关键点**：R 从最小值开始递增，找到的第一个可行方案通常浪费最小。

### 3.3 范围分解：mpu_decompose_impl

**三阶段策略**：

```
阶段 1 — 单 region 尝试:
    if mpu_try_single(addr, size, &region):
        return 1  // 最优：1 个 region

阶段 2 — 双 region 拆分（max_regions ≥ 2）:
    策略 A: 在所有 2 的幂次边界 (32B ~ 2GB) 处拆分
    策略 B: 在中点按 align_power_of_2(size/2) 拆分
    if 左右两半各自 try_single 成功:
        return 2

阶段 3 — 贪心覆盖（max_regions ≥ 2）:
    cursor = addr
    while cursor < addr + size:
        取从 cursor 开始能覆盖的最大 region
        cursor += 覆盖的字节数
    return region_count
```

**设计决策**：阶段 1 成功则立即返回，**region 数量优先于 waste**。代价是可能产生更大的 waste（如用 32KB region 保护 10KB，waste=2KB），但节省了宝贵的 region 资源。

### 3.4 候选方案评分

```
优先级（从高到低）：
1. region 数量少  →  region 是硬件稀缺资源（仅 8 个）
2. waste 小       →  保护但未使用的字节数
3. 地址靠前      →  减少堆碎片
```

### 3.5 空闲块搜索

通过 `kmem_get_free_next()` 安全迭代器遍历所有满足 `size` 条件的空闲块，对每个块尝试多个对齐偏移（0, 32, 64, ..., 4096），找到满足 MPU 覆盖的最优候选。

遇到"完美方案"（1 region + 0 waste）时提前退出搜索。

---

## 4. 数据结构

### 4.1 mpu_cover_region_t — 单 region 覆盖描述

```c
typedef struct mpu_cover_region {
    umword_t base;   // region 基地址（对齐到 size）
    umword_t size;   // region 大小（2 的幂次）
    uint8_t  srd;    // 子区域禁止位图（0 = 全部启用）
} mpu_cover_region_t;
```

### 4.2 mpu_cover_t — 完整覆盖方案

```c
#define MPU_COVER_MAX_REGIONS 3  // 理论最多 3 个 region

typedef struct mpu_cover {
    mpu_cover_region_t regions[MPU_COVER_MAX_REGIONS];
    uint8_t  count;   // 实际使用的 region 数
    uint32_t waste;   // 保护但未使用的字节数
} mpu_cover_t;
```

### 4.3 region_info_t — 任务 MPU region 描述符

```c
typedef struct region_info {
    umword_t start_addr;        // 申请内存的起始地址
    umword_t size;              // 实际申请的内存大小
#if IS_ENABLED(CONFIG_MPU)
    umword_t block_start_addr;  // MPU 保护的块起始地址
    umword_t block_size;        // 保护的块大小
    umword_t rbar;              // RBAR 寄存器值
    umword_t rasr;              // RASR 寄存器值
    uint8_t region;             // SRD 子区域禁止位图
    uint8_t slot;               // region 槽位索引 (0-7)
#endif
} region_info_t;
```

---

## 5. 公共 API

### 5.1 mpu_mem_alloc

```c
/**
 * @brief MPU 感知的内存分配
 *
 * @param  task         所属任务
 * @param  size         请求字节数（内部向上对齐到 4）
 * @param  attrs        MPU 访问权限（REGION_RWX 等）
 * @param  regions_out  成功时填入 region_info_t 数组
 * @param  count_out    成功时返回实际使用的 region 数
 * @param  max_regions  允许消耗的最大 region 数
 * @return 已保护内存指针，失败返回 NULL
 */
void *mpu_mem_alloc(struct task *task, size_t size, uint8_t attrs,
                    region_info_t *regions_out, uint8_t *count_out,
                    uint8_t max_regions);
```

### 5.2 mpu_mem_free

```c
/**
 * @brief 释放 mpu_mem_alloc 分配的内存
 *
 * @param  task     所属任务
 * @param  ptr      之前返回的内存指针
 * @param  regions  mpu_mem_alloc 填入的 region_info_t 数组
 * @param  count    region 数量
 */
void mpu_mem_free(struct task *task, void *ptr,
                  region_info_t *regions, uint8_t count);
```

### 5.3 mpu_decompose（纯函数，用于测试）

```c
/**
 * @brief 将地址范围分解为 MPU region 集合
 *
 * @return 使用的 region 数（>0），失败返回 -1
 */
int mpu_decompose(umword_t addr, umword_t size,
                  uint8_t max_regions, mpu_cover_t *out);
```

### 5.4 Region Slot 管理

```c
int  mpu_alloc_region_slot(task_mem_t *mem);       // 分配 slot，返回索引
void mpu_free_region_slot(task_mem_t *mem, int slot); // 释放 slot
int  mpu_count_free_slots(task_mem_t *mem);        // 统计空闲 slot 数
```

### 5.5 批量 Region 配置

```c
void mpu_region_set_batch(const region_info_t *regions, uint8_t count);
```

一次性禁用 MPU → 配置所有 region → 重新使能，避免逐次 `mpu_region_set` 的 2N 次 MPU 开关开销。

---

## 6. 使用示例

### 6.1 基本用法

```c
// 为当前任务分配 10KB 受 MPU 保护的内存
region_info_t regions[2];
uint8_t count;
void *buf = mpu_mem_alloc(task_get_current(), 10240, REGION_RWX,
                           regions, &count, 2);
if (buf) {
    // 使用 buf...
    // regions[0..count-1] 保存了 MPU 配置信息

    // 释放
    mpu_mem_free(task_get_current(), buf, regions, count);
}
```

### 6.2 任务栈保护

```c
// 创建任务时分配受保护的栈
#define TASK_STACK_SIZE 4096

region_info_t stack_regions[2];
uint8_t region_count;
void *stack = mpu_mem_alloc(task, TASK_STACK_SIZE, REGION_RWX,
                             stack_regions, &region_count, 2);
if (!stack) {
    return -ENOMEM;
}
// stack 已被 MPU 保护，region_count ≤ 2
```

### 6.3 任务切换时的 Region 重载

任务切换时，调度器调用 `mpu_switch_to_task()`，该函数遍历当前任务的 `pt_regions` 数组，根据位图判断每个 slot 是否被分配：

- 已分配：调用 `ARM_MPU_SetRegionEx` 加载 rbar/rasr
- 未分配：调用 `ARM_MPU_ClrRegion` 清除

一次性禁用/使能 MPU，减少硬件操作开销。

---

## 7. 关键文件

| 文件 | 说明 |
|------|------|
| `mkrtos_knl/src/knl/mpu/mpu_mem.c` | 核心算法实现 |
| `mkrtos_knl/inc/knl/mpu_mem.h` | 公共 API 头文件 |
| `mkrtos_knl/inc/knl/task_mem.h` | `region_info_t` / `task_mem_t` 定义 |
| `mkrtos_knl/arch/cortex-m/mpu.c` | 硬件 MPU 操作（含批量配置 + 任务切换） |
| `mkrtos_knl/arch/cortex-m/inc/asm/mpu_armv7.h` | ARMv7-M MPU 寄存器宏 |
| `mkrtos_knl/src/knl/mm_chain.c` | 底层链式堆管理器 |
| `mkrtos_knl/test/test_mpu_mem.c` | 31 个单元测试（含 500 次随机迭代） |

---

## 8. 设计决策记录

| 决策 | 原因 |
|------|------|
| Region 数量优先于 waste | Cortex-M 仅 8 个 region，每省一个都至关重要 |
| 单 region 成功立即返回 | 避免在 sub-region 已覆盖的场景下浪费搜索时间 |
| 使用 kmem_get_free_next 安全迭代器 | 持锁返回 next 指针，消除 TOCTOU 竞态 |
| 批量配置 MPU regions | 减少 MPU 开关次数（2N → 1） |
| 分配 size 字节而非整 region | sub-region disable 使未用部分不受保护，无需独占 |
| mpu_mem_free 使用 kmem_free_align | 兼容对齐分配的隐藏指针路径 |

---

## 9. 已知限制

1. **Sub-region 粒度 waste**：当请求大小不是 `region_size/8` 的倍数时，必然有 waste。例如 16B 请求在 256B region 中至少浪费 16B（粒度为 32B）。

2. **阶段 1 可能产生较大 waste**：region 数量优先的策略下，可能用 32KB region 保护 10KB（waste=2KB），而非 8KB+2KB 双 region（waste=0）。

3. **TOCTOU 缓解而非消除**：搜索和分配之间存在窗口，通过分配后重新验证来检测，不匹配时释放重试。

4. **MemManage 故障处理为最小实现**：当前仅输出诊断信息后挂起，未实现缺页模拟和任务终止。

5. **单内存节点**：当前仅搜索 `mem_manage[0]`（第一个内存节点）。多节点支持需扩展 `mpu_search_free_blocks`。

---

## 10. 测试覆盖

测试套件位于 `test_mpu_mem.c`，共 31 个用例：

| 类别 | 数量 | 说明 |
|------|------|------|
| A（确定性分解） | 14 | 对齐、sub-region、边界、高位地址、多尺寸 |
| R（随机测试） | 5 | 各 100 次迭代：覆盖验证、固定 4KB、边界、SRD 验证、waste 合理性 |
| V（覆盖验证） | 2 | 无间隙性、SRD 一致性 |
| B（Slot 管理） | 5 | 顺序分配、重用、计数、随机压力（200 次）、非法参数 |

随机测试使用 xorshift32 LCG + 固定 seed，确保可复现。
