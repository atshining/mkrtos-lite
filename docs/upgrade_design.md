# MKRTOS 固件升级系统设计文档

## 概述

为 MKRTOS-Lite 添加完整的固件在线升级能力，支持 Bootloader A/B 交替热升级、Kernel 冷升级（含自动回退）和 App 文件系统升级。

## 架构

```
SPI Flash (16MB+):
  kernel_bak   600KB  升级前自动备份当前内核
  kernel_golden 600KB  upgrade confirm 确认的金内核
  w25q_fs      剩余   LittleFS (/upgrade/ 存放升级包)

内部 Flash (1MB):
  boot_sel    4KB   0x08000000  选择器(出厂烧录永不升级)
  boot_a     12KB   0x08001000  Boot槽位A
  boot_b     12KB   0x08004000  Boot槽位B
  cfg_a       4KB   0x08007000  升级配置A
  cfg_b       4KB   0x08008000  升级配置B
  kernel    600KB   0x08009000  内核
  appfs     376KB   0x0809F000  AppFS
```

## 核心机制

| 机制 | 说明 |
|------|------|
| Boot A/B 交替 | cfg 中 `active_boot_slot` 标志切换，升级时写非活跃槽 |
| cfg 双备份 | cfg_a + cfg_b，各存相同结构 + seq 序号，CRC 校验选最新 |
| boot_sel 永不动 | 4KB 选择器出厂后永不升级，只负责读 cfg → 选槽 → 跳转 |
| kernel_bak 自动备份 | 升级前复制当前内核，升级失败优先回退 |
| kernel_golden 金内核 | `upgrade confirm` 后确认的安全内核，最后防线 |
| 三次恢复优先级 | kernel_bak > kernel_golden > UART XMODEM 恢复模式 |

## Shell 命令

```
upgrade boot   <path>   升级 bootloader (A/B交替)
upgrade kernel <path>   暂存内核升级 (需 reboot)
upgrade app    <path>   安装应用
upgrade status          查看升级状态
upgrade confirm         确认当前内核 (清零 boot_count)
upgrade golden-update   强制刷新金内核
upgrade version         查看版本号
```

## 新增文件清单

### Bootloader 侧 (`mkrtos_boot/`)

| 文件 | 说明 |
|------|------|
| `src/boot_sel.c` | boot_sel 选择器 (4KB, 出厂永不升级) |
| `src/upgrade_boot.c` | Bootloader 升级处理 (KERNEL_PENDING/内核恢复/cfg写回) |
| `src/recovery.c` | XMODEM UART 恢复模式 |
| `bsp/stm32f205rft6/flash_write.c` | 内部Flash擦写 (借鉴 FLASH_EraseSectorExt) |
| `bsp/stm32f205rft6/spi_read_min.c` | 最小SPI Flash读取 |
| `bsp/stm32f205rft6/link_sel.lds`+`.lds.S` | boot_sel链接脚本 (4KB) |
| `bsp/stm32f205rft6/startup_sel.S` | boot_sel启动汇编 |
| `inc/upgrade_flags.h` | 共享头: cfg结构/镜像格式/CRC32/版本工具 |

### 内核侧 (`mkrtos_knl/`)

| 文件 | 说明 |
|------|------|
| `inc/knl/upgrade.h` | 升级API声明 |
| `inc/knl/version.h.in` | 版本号模板 (CMake生成) |
| `src/knl/upgrade.c` | 升级核心: 镜像校验/boot/kernel/app升级 |
| `src/knl/upgrade_cfg.c` | cfg双分区原子读写 |
| `src/knl/upgrade_cmd.c` | Shell命令实现 |

### 测试

| 文件 | 说明 |
|------|------|
| `test/test_upgrade.c` | 内核单元测试 (41用例) |
| `mkrtos_tool/upgrade_pack/upgrade_pack.py` | 升级包打包工具 |
| `mkrtos_tool/upgrade_pack/test_upgrade_pack.py` | 打包工具测试 (30用例) |

## 修改文件清单

| 文件 | 修改内容 |
|------|---------|
| `mkrtos_configs/netduino2_partitions.csv` | 新分区布局 (11分区) |
| `mkrtos_configs/netduino2_defconfig` | CONFIG_UPGRADE, 1MB Flash, 600KB内核 |
| `mkrtos_knl/Kconfig` | BOOTSEL/Bootstrap/FLASH_SECTOR/UPGRADE 配置项 |
| `mkrtos_boot/bsp/.../link.lds`+`.lds.S` | boot_a链接地址→0x08001000, 12KB |
| `mkrtos_boot/bsp/.../start.c` | KERNEL_IMG_START_ADDR→0x09000, upgrade_boot_process调用 |
| `mkrtos_knl/arch/cortex-m/link.lds`+`.lds.S` | kernel链接地址→0x08009000 |
| `mkrtos_knl/arch/.../system_stm32f2xx.c` | VECT_TAB_OFFSET→0x9000 |
| `mkrtos_boot/CMakeLists.txt` | 分离boot_sel+bootstrap构建 |
| `mkrtos_knl/CMakeLists.txt` | 版本号注入(git describe→version.h) |
| `mkrtos_knl/src/knl/CMakeLists.txt` | boot/shell include路径 |
| `mkrtos_knl/test/CMakeLists.txt` | upgrade测试套件注册 |
| `mkrtos_knl/test/test_main.c` | upgrade_test_suite注册 |
| `mkrtos_boot/inc/boot_info.h` | FLASH_PART_MAX 8→16 |
| `mkrtos_img/package_img.sh` | 适配新分区偏移 |
| `mkrtos_tool/partition_gen/gen_partition_table.py` | FLASH_PART_MAX 8→16 |
| `mkrtos_knl/src/drv/flash_stm32f2xx.c` | FLASH_SIZE→CONFIG_SYS_TEXT_SIZE, 移除sector_table BSS |

## 测试状态

### ✅ QEMU 测试通过

| 测试项 | 结果 |
|--------|------|
| QEMU 启动 (CONFIG_UPGRADE=y) | ✅ |
| 分区表解析 (11分区全部创建) | ✅ |
| cfg 双分区识别 (未初始化→RAM默认值) | ✅ |
| `upgrade version` | ✅ |
| `upgrade status` | ✅ |
| `upgrade golden-update` (150 blocks, 进度显示) | ✅ |
| `upgrade confirm` (boot_count reset) | ✅ |
| `upgrade boot /noexist` (错误处理) | ✅ |
| `upgrade kernel /noexist` (错误处理) | ✅ |
| `upgrade app /noexist` (错误处理) | ✅ |
| `upgrade_pack.py` 单元测试 (30用例) | ✅ |

### ⚠️ 编译通过但未在 QEMU 验证

| 测试项 | 原因 |
|--------|------|
| `upgrade boot` (真实升级) | 需要 Ymodem 传输升级包文件 |
| `upgrade kernel` (真实升级) | 需要 Ymodem 传输升级包文件 |
| `upgrade app` (真实安装) | 需要 AppFS 安装流程 |
| Boot A/B 交替切换 | 需要至少一次成功升级后 reboot 验证 |
| kernel_bak 自动备份回退 | 需要模拟升级失败场景 |
| kernel_golden 恢复 | 需要模拟 kernel_bak 也损坏 |
| UART XMODEM 恢复模式 | 需要硬件 UART 配合测试 |
| boot_sel 双槽故障切换 | 需要模拟 boot 分区损坏 |
| 内核单元测试 (41用例) | 测试框架 MPU 故障(内核地址迁移引起) |
| 掉电保护 | 需要硬件/JTAG 模拟 |

### 🔴 已知问题

- **内核测试框架 (test 命令)**: 内核地址从 0x08004000 迁移到 0x08009000 后，测试框架在首个套件崩溃 (MPU MemManage Fault)。所有升级 Shell 命令不受影响。需 JTAG/GDB 定位根因。

## 配置宏

```kconfig
CONFIG_BOOTSEL_TEXT_SIZE=0x1000     # boot_sel 大小 (4KB)
CONFIG_BOOTSTRAP_TEXT_SIZE=0x3000   # 单个boot槽大小 (12KB)
CONFIG_KNL_TEXT_SIZE=0x96000        # 内核大小 (600KB)
CONFIG_SYS_TEXT_SIZE=0x100000       # 内部Flash总大小 (1MB)
CONFIG_APPFS_TEXT_SIZE=0x5E000      # AppFS大小 (376KB)
CONFIG_FLASH_SECTOR_SIZE=0x1000     # Flash扇区大小 (4KB, QEMU)
CONFIG_UPGRADE=y                    # 启用升级系统
CONFIG_UPGRADE_BOOT_MAX_RETRIES=3   # 最大启动重试次数
```
