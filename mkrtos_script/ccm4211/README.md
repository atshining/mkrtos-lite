# CCM4211 固件下载指南

## 硬件要求

| 项目 | 说明 |
|------|------|
| 调试器 | **CMSIS-DAP / DAPLink**（ST-Link 不支持） |
| 目标板 | CCM4211 开发板（ats_hmi_80480_001） |
| 接线 | GND、SWCLK、SWDIO、VCC（目标电压检测） |

> **为什么不支持 ST-Link？** CCM4211 的 AHB-AP（调试端口）为非 ARM 标准设计（designer=0xBD），ST-Link 的批量内存写入指令 `JTAG_WRITEMEM_32BIT` 不被接受，导致编程阶段报 AP error。

## 软件安装

```bash
pip install pyocd
```

## 快速开始

### 1. 编译固件

```bash
export TOOLCHAIN=/path/to/arm-none-eabi/bin/
bash mkrtos_script/build_ats_hmi_80480_001.sh
```

编译产物：
- `build/mkrtos_boot/bootstrap.bin` — 引导程序
- `build/output/mkrtos.elf` — 内核

### 2. 连接调试器

```bash
# 确认 DAPLink 被识别
pyocd list --probes
```

应显示类似：
```
#   Probe/Board             Unique ID
0   Arm DAPLink CMSIS-DAP   62B93BBE4B9269D8266BFCC6AD86E044
```

### 3. 下载固件

```bash
# 方式 A: 一键脚本
cd mkrtos_script
bash download_ccm4211.sh              # 烧录 bootstrap + kernel
bash download_ccm4211.sh boot         # 仅烧录 bootstrap
bash download_ccm4211.sh kernel       # 仅烧录 kernel
bash download_ccm4211.sh all --erase  # 全片擦除后烧录

# 方式 B: 直接 pyocd 命令
pyocd flash --target cortex_m -M under-reset -f 200000 \
    --script mkrtos_script/ccm4211/ccm4211_flash.py \
    build/output/mkrtos.elf
```

> **注意**：速度约 7-9 kB/s，kernel 1.5MB 需要约 3.5 分钟。

### 4. 验证下载

烧录完成后脚本会自动读回验证。也可手动验证：

```bash
pyocd erase --target cortex_m -M under-reset -f 200000 \
    --script mkrtos_script/ccm4211/ccm4211_flash.py --chip
```

## FLM 文件说明

| 文件 | 地址 | SSI 控制器 | 用途 |
|------|------|-----------|------|
| `ccm4211_spi_flash6_16M.FLM` | 0x14000000 | SSI3 | 默认，当前使用 |
| `ccm4211_spi_flash4_16M.FLM` | 0x10000000 | SSI1 | 备用 |

如需切换 FLM，修改 `ccm4211_flash.py` 中的 `FLM` 和 `FLASH_START` 变量：

```python
FLM = ".../ccm4211_spi_flash4_16M.FLM"
FLASH_START = 0x10000000
```

## 文件说明

```
mkrtos_script/
├── download_ccm4211.sh          # 一键下载脚本
└── ccm4211/
    ├── README.md                # 本文档
    ├── ccm4211_flash.py          # pyOCD user script（核心）
    ├── ccm4211_target.py         # 自定义 Target 类（备选方案）
    ├── ccm4211_spi_flash6_16M.FLM  # Keil FLM 算法文件
    ├── ccm4211_spi_flash4_16M.FLM  # Keil FLM 算法文件（备选）
    ├── make_pack.sh             # 打包 CMSIS-PACK（已弃用）
    └── CCM4211_DFP.pdsc         # CMSIS-PACK 描述文件（已弃用）
```

## 故障排查

### 连接失败 "No ACK" 或 "DP error"

1. 确认调试器接线正确（GND、SWCLK、SWDIO、VCC）
2. 确认开发板已上电
3. 降低 SWD 频率：`-f 100000`

### 编程报错 "Memory transfer fault"

- 确认使用的是 **DAPLink/CMSIS-DAP** 而非 ST-Link
- 如果同时插了多个调试器，用 `-u <unique_id>` 指定 DAPLink

### 烧录后程序不运行

检查 `CONFIG_SYS_TEXT_ADDR` 与 FLM 地址一致：
- flash6 FLM → `CONFIG_SYS_TEXT_ADDR=0x14000000`
- flash4 FLM → `CONFIG_SYS_TEXT_ADDR=0x10000000`

## 在线调试

### 启动 GDB Server

```bash
# 方式 A：一键启动 Server + GDB
bash mkrtos_script/debug_ccm4211.sh --gdb

# 方式 B：分步操作
# 终端 1：启动 Server（前台阻塞）
bash mkrtos_script/debug_ccm4211.sh

# 终端 2：连接 GDB
arm-none-eabi-gdb -ex 'target remote :3333' build/output/mkrtos.elf

# 方式 C：后台 Server
bash mkrtos_script/debug_ccm4211.sh --server-only
```

### GDB 快捷命令

加载预置调试命令：
```
(gdb) source mkrtos_script/ccm4211/.gdbinit
```

| 命令 | 说明 |
|------|------|
| `ccm` | 连接目标并 halt |
| `ccm-reset` | 复位芯片 |
| `ccm-main` | 在 main 处设临时断点并运行 |
| `ccm-fault` | 查看 HardFault/MemManage/BusFault 寄存器 |
| `ccm-regs` | 查看 R0-R4, LR, PC, xPSR |
| `ccm-thread` | 查看当前线程 SP/MSP/PSP |
| `ccm-cont` | 继续运行 |
| `ccm-next` | 单步跳过 |
| `ccm-step` | 单步进入 |

### 调试常见场景

```bash
# 排查 HardFault
(gdb) ccm
(gdb) ccm-fault
(gdb) bt          # 查看调用栈
(gdb) info frame  # 查看栈帧

# 排查死循环
(gdb) ccm
(gdb) Ctrl+C      # 中断运行
(gdb) bt          # 停在哪个函数

# 查看变量
(gdb) ccm-main
(gdb) p variable_name
(gdb) p/x *ptr
```

### 极慢的烧录速度

约 7-9 kB/s 是正常速度。为提高速度可以：
- 提高 SWD 频率：`-f 1000000`（部分调试器支持）
- 使用 Keil MDK 下载（原生支持 FLM，速度更快）
