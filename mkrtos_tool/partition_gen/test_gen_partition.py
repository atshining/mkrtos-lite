#!/usr/bin/env python3
"""gen_partition_table.py 的正确性测试套件

运行方式: python3 test_gen_partition.py
"""

import os
import sys
import tempfile
import subprocess

PASS = 0
FAIL = 0
SCRIPT = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                      "gen_partition_table.py")


def run_gen(csv_content, autoconf_content):
    """运行代码生成器，返回 (returncode, inc_output, sh_output, stderr)。"""
    with tempfile.NamedTemporaryFile(mode='w', suffix='.csv', delete=False) as fcsv, \
         tempfile.NamedTemporaryFile(mode='w', suffix='.h', delete=False) as fauto, \
         tempfile.NamedTemporaryFile(mode='w', suffix='.inc', delete=False) as finc, \
         tempfile.NamedTemporaryFile(mode='w', suffix='.sh', delete=False) as fsh:

        fcsv.write(csv_content); fcsv.flush()
        fauto.write(autoconf_content); fauto.flush()
        ip, sp = finc.name, fsh.name

    try:
        r = subprocess.run(
            [sys.executable, SCRIPT,
             '--csv', fcsv.name,
             '--autoconf', fauto.name,
             '--output-inc', ip,
             '--output-sh', sp],
            capture_output=True, text=True, timeout=10
        )
        inc = open(ip).read() if os.path.exists(ip) else ""
        sh = open(sp).read() if os.path.exists(sp) else ""
        return r.returncode, inc, sh, r.stderr
    finally:
        for f in [fcsv.name, fauto.name, ip, sp]:
            try: os.unlink(f)
            except OSError: pass


def check(name, condition, detail=""):
    global PASS, FAIL
    if condition:
        PASS += 1
        print(f"  \033[32m✓\033[0m {name}")
    else:
        FAIL += 1
        print(f"  \033[31m✗\033[0m {name}  FAILED: {detail}")


DEFAULT_AUTOCONF = """\
#define CONFIG_SYS_TEXT_ADDR 0x8000000
#define CONFIG_SYS_TEXT_SIZE 0x100000
#define CONFIG_SYS_DATA_ADDR 0x20000000
#define CONFIG_SYS_DATA_SIZE 0x2000000
#define CONFIG_BOOTSTRAP_TEXT_SIZE 0x2000
#define CONFIG_KNL_TEXT_SIZE 0x10000
#define CONFIG_APPFS_TEXT_SIZE 0x20000
"""

VALID_CSV = """\
#===DEVICES===
flash0, 4096, ${CONFIG_SYS_TEXT_SIZE}/4096, 1, 4, 0
flash-spi1, 4096, DRIVER, 1, 256, 1

#===PARTITIONS===
boot, flash0, 0, ${CONFIG_BOOTSTRAP_TEXT_SIZE}/4096
kernel, flash0, auto, ${CONFIG_KNL_TEXT_SIZE}/4096
appfs, flash0, auto, ${CONFIG_APPFS_TEXT_SIZE}/4096
littlefs, flash0, auto, FILL
w25q_fs, flash-spi1, 0, FILL
"""


# ============================================================
# 测试 1: 基础正确性
# ============================================================

def test_1_basic_correctness():
    print("\n=== 测试 1: 基础正确性 ===")

    rc, inc, sh, err = run_gen(VALID_CSV, DEFAULT_AUTOCONF)
    check("脚本正常退出 (rc=0)", rc == 0, f"rc={rc}, stderr={err[:200]}")

    # 分区和设备名
    for name in ['boot', 'kernel', 'appfs', 'littlefs', 'w25q_fs',
                 'flash0', 'flash-spi1']:
        check(f".inc 包含 {name}", f'"{name}"' in inc)

    # 特殊值注释
    check(".inc 包含 DRIVER 注释", 'DRIVER' in inc)
    check(".inc 包含 FILL 注释", 'FILL' in inc)

    # 计数
    check(".inc dev_num = 2", 'dev_num = 2' in inc)
    check(".inc part_num = 5", 'part_num = 5' in inc)

    # C 宏保留
    for macro in ['CONFIG_BOOTSTRAP_TEXT_SIZE', 'CONFIG_KNL_TEXT_SIZE',
                  'CONFIG_SYS_TEXT_SIZE', 'CONFIG_APPFS_TEXT_SIZE']:
        check(f".inc 保留 {macro} 宏", macro in inc)

    # .sh 值验证 (默认 Kconfig: bootstrap=8KB, knl=64KB, appfs=128KB, flash=1MB)
    check(".sh BLOCK_SIZE=4096", 'BLOCK_SIZE=4096' in sh)
    check(".sh BOOTSTRAP_TEXT_SIZE=8192 (0x2000)", 'BOOTSTRAP_TEXT_SIZE=8192' in sh)
    check(".sh KNL_TEXT_SIZE=65536 (0x10000)", 'KNL_TEXT_SIZE=65536' in sh)
    check(".sh boot start=0", 'BOOT_START_BLOCK=0' in sh)
    check(".sh boot count=2", 'BOOT_BLOCK_COUNT=2' in sh)
    check(".sh kernel count=16", 'KERNEL_BLOCK_COUNT=16' in sh)
    check(".sh appfs count=32", 'APPFS_BLOCK_COUNT=32' in sh)
    # littlefs: 50*4096 = 204800
    check(".sh littlefs byte_offset=204800",
          'LITTLEFS_BYTE_OFFSET=$(( 50 * 4096 ))' in sh)


# ============================================================
# 测试 2: 表达式求值
# ============================================================

def test_2_expressions():
    print("\n=== 测试 2: 表达式求值 ===")

    # 十六进制常量
    csv = """\
#===DEVICES===
flash0, 0x1000, 256, 1, 4, 0
#===PARTITIONS===
boot, flash0, 0x0, 0x8
"""
    rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
    check("0x1000 → 4096 (int)", 'BLOCK_SIZE=4096' in sh)
    check("0x0 → 0 (C)", '.start_block = 0x0' in inc or '.start_block = 0' in inc)
    check("0x8 → 8 (C)", '.block_count = 0x8' in inc or '.block_count = 8' in inc)
    check("0x8 → 8 (int)", 'BOOT_BLOCK_COUNT=8' in sh)

    # 算术表达式
    csv = """\
#===DEVICES===
flash0, 4096, 100 + 156, 1, 4, 0
#===PARTITIONS===
boot, flash0, 0, 2 * 3 + 1
"""
    rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
    # 在 .inc 中表达式被保留为 C 代码，在 .sh 中计算为整数
    check(".inc block_count=100+156 (保留为C)", '.block_count = 100 + 156' in inc)
    check(".sh 设备 blocks=256 (100+156)", 'FLASH0_BLOCK_COUNT=256' in sh)
    check(".inc count=2*3+1 (保留为C)", '.block_count = 2 * 3 + 1' in inc)
    check(".sh 分区 blocks=7 (2*3+1)", 'BOOT_BLOCK_COUNT=7' in sh)


# ============================================================
# 测试 3: auto 特殊值
# ============================================================

def test_3_auto():
    print("\n=== 测试 3: auto 特殊值 ===")

    csv = """\
#===DEVICES===
flash0, 4096, 256, 1, 4, 0
#===PARTITIONS===
p1, flash0, 0, 10
p2, flash0, auto, 20
p3, flash0, auto, 30
"""
    rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
    check("rc=0", rc == 0, f"stderr={err[:200]}")

    # .inc 中有 C 表达式累加
    check("p2 start=(0)+(10) (C)", '(0) + (10)' in inc)
    check("p3 start=((0)+(10))+(20) (C)", '10)) + (20)' in inc or '0) + (10)) + (20)' in inc)

    # .sh 中有正确整数值
    check("p2 start=10 (int)", 'P2_START_BLOCK=10' in sh)
    check("p3 start=30 (int)", 'P3_START_BLOCK=30' in sh)
    check("p2 count=20 (int)", 'P2_BLOCK_COUNT=20' in sh)
    check("p3 count=30 (int)", 'P3_BLOCK_COUNT=30' in sh)

    # auto 但没有上一分区 → 报错
    csv_no_prev = """\
#===DEVICES===
flash0, 4096, 256, 1, 4, 0
#===PARTITIONS===
p1, flash0, auto, 10
"""
    rc, _, _, err = run_gen(csv_no_prev, DEFAULT_AUTOCONF)
    check("auto 无前一分区时报错", rc != 0, f"err={err[:100]}")


# ============================================================
# 测试 4: FILL 特殊值
# ============================================================

def test_4_fill():
    print("\n=== 测试 4: FILL 特殊值 ===")

    # FILL 在 flash0 上
    csv = """\
#===DEVICES===
flash0, 4096, ${CONFIG_SYS_TEXT_SIZE}/4096, 1, 4, 0
#===PARTITIONS===
boot, flash0, 0, 5
kernel, flash0, auto, FILL
"""
    rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
    check("FILL C 表达式包含 CONFIG_SYS_TEXT_SIZE",
          'CONFIG_SYS_TEXT_SIZE / 4096' in inc)
    # 5 blocks used, 256 total → 251 remaining
    check(".sh kernel count=251", 'KERNEL_BLOCK_COUNT=251' in sh)

    # FILL 在 DRIVER 设备上 → block_count=0 (运行时确定)
    csv_drv = """\
#===DEVICES===
flash-spi1, 4096, DRIVER, 1, 256, 1
#===PARTITIONS===
data, flash-spi1, 0, FILL
"""
    rc, inc, sh, err = run_gen(csv_drv, DEFAULT_AUTOCONF)
    check("DRIVER 设备 FILL → block_count=0 (C)",
          '.block_count = 0' in inc and 'runtime-determined' in inc)
    check(".sh DRIVER 设备 FILL → count=0",
          'DATA_BLOCK_COUNT=0' in sh)

    # FILL 在非 flash0 正常设备上
    csv_ext = """\
#===DEVICES===
ext, 4096, 512, 1, 4, 1
#===PARTITIONS===
start, ext, 0, 100
rest, ext, auto, FILL
"""
    rc, inc, sh, err = run_gen(csv_ext, DEFAULT_AUTOCONF)
    check("FILL 在正常设备上 → 正常", rc == 0)
    check(".sh rest count=412 (512-100)", 'REST_BLOCK_COUNT=412' in sh)


# ============================================================
# 测试 5: DRIVER 特殊值
# ============================================================

def test_5_driver():
    print("\n=== 测试 5: DRIVER 特殊值 ===")

    csv = """\
#===DEVICES===
flash-spi1, 4096, DRIVER, 1, 256, 1
#===PARTITIONS===
data, flash-spi1, 0, 64
"""
    rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
    check("DRIVER block_count=0 (C)", '.block_count = 0,' in inc)
    check("DRIVER 注释", 'DRIVER' in inc)
    check(".sh 设备 count=0", 'FLASH_SPI1_BLOCK_COUNT=0' in sh)

    # DRIVER 设备的分区可以有明确的 block_count
    check("DRIVER 设备分区正常 (count=64)", 'DATA_BLOCK_COUNT=64' in sh)

    # hex 常量会被保留为 C 代码
    csv_hex = """\
#===DEVICES===
flash0, 4096, 0x100, 1, 4, 0
#===PARTITIONS===
boot, flash0, 0, 10
"""
    rc, inc, sh, err = run_gen(csv_hex, DEFAULT_AUTOCONF)
    check("0x100 保留为 C (0x100=256)", '0x100' in inc)

    # .sh 中 0x100 被计算为 256
    check(".sh 0x100→256", 'FLASH0_BLOCK_COUNT=256' in sh)


# ============================================================
# 测试 6: 验证逻辑
# ============================================================

def test_6_validation():
    print("\n=== 测试 6: 验证逻辑 ===")

    tests = [
        ("重复设备名",
         "#===DEVICES===\nflash0, 4096, 256, 1, 4, 0\nflash0, 4096, 100, 1, 4, 1\n#===PARTITIONS===\n"),
        ("重复分区名",
         "#===DEVICES===\nflash0, 4096, 256, 1, 4, 0\n#===PARTITIONS===\nboot, flash0, 0, 10\nboot, flash0, 10, 10\n"),
        ("引用不存在设备",
         "#===DEVICES===\nflash0, 4096, 256, 1, 4, 0\n#===PARTITIONS===\nboot, nonexistent, 0, 10\n"),
        ("设备数 > 2 (FLASH_DEV_MAX)",
         "#===DEVICES===\nflash0, 4096, 256, 1, 4, 0\nflash1, 4096, 256, 1, 4, 1\nflash2, 4096, 256, 1, 4, 2\n#===PARTITIONS===\n"),
        ("分区数 > 8 (FLASH_PART_MAX)",
         "#===DEVICES===\nflash0, 4096, 256, 1, 4, 0\n#===PARTITIONS===\n" +
         "\n".join(f"p{i}, flash0, {i*10}, 10" for i in range(9))),
        ("设备字段不足 (5 < 6)",
         "#===DEVICES===\nflash0, 4096, 256, 1, 4\n#===PARTITIONS===\n"),
        ("分区字段不足 (1 < 4)",
         "#===DEVICES===\nflash0, 4096, 256, 1, 4, 0\n#===PARTITIONS===\nboot\n"),
        ("无效算术 (括号不匹配)",
         "#===DEVICES===\nflash0, 4096, (1+), 1, 4, 0\n#===PARTITIONS===\n"),
        ("未知 Kconfig 宏",
         "#===DEVICES===\nflash0, 4096, ${CONFIG_UNKNOWN}/4096, 1, 4, 0\n#===PARTITIONS===\n"),
        ("重叠分区 (同一设备上)",
         "#===DEVICES===\nflash0, 4096, 100, 1, 4, 0\n#===PARTITIONS===\np1, flash0, 0, 60\np2, flash0, 50, 60\n"),
    ]

    for name, csv in tests:
        rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
        check(f"{name} → 报错", rc != 0, f"stderr={err[:100]}" if rc == 0 else "")

    # 无节标记的数据行：仅警告，生成空表 (rc=0)
    csv_nosection = "boot, flash0, 0, 10\n"
    rc, inc, sh, err = run_gen(csv_nosection, DEFAULT_AUTOCONF)
    check("缺少节标记 → 警告但正常退出 (rc=0)", rc == 0 and 'Warning' in err)
    check("生成空分区表 (dev_num=0)", 'dev_num = 0' in inc)


# ============================================================
# 测试 7: 边界情况
# ============================================================

def test_7_edge_cases():
    print("\n=== 测试 7: 边界情况 ===")

    # 空分区表
    csv = """\
#===DEVICES===
flash0, 4096, 256, 1, 4, 0
#===PARTITIONS===
"""
    rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
    check("空分区表 → 正常", rc == 0, f"stderr={err[:200]}")
    check("part_num = 0", 'part_num = 0' in inc)

    # 单设备单分区
    csv = """\
#===DEVICES===
flash0, 4096, 256, 1, 4, 0
#===PARTITIONS===
root, flash0, 0, 256
"""
    rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
    check("单设备单分区 → 正常", rc == 0)

    # FILL 填满整个设备 (start=0, FILL)
    csv = """\
#===DEVICES===
flash0, 4096, 256, 1, 4, 0
#===PARTITIONS===
whole, flash0, 0, FILL
"""
    rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
    check("FILL 填满整个设备 → 正常", rc == 0)
    check(".sh whole count=256", 'WHOLE_BLOCK_COUNT=256' in sh)

    # 十六进制 Kconfig 值
    csv = """\
#===DEVICES===
flash0, 4096, ${CONFIG_SYS_TEXT_SIZE}/4096, 1, 4, 0
#===PARTITIONS===
boot, flash0, 0, ${CONFIG_BOOTSTRAP_TEXT_SIZE}/4096
"""
    rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
    check("hex Kconfig 正常", rc == 0)
    check("保留 CONFIG_BOOTSTRAP_TEXT_SIZE/4096 宏",
          'CONFIG_BOOTSTRAP_TEXT_SIZE/4096' in inc)
    # 0x2000/4096 = 8192/4096 = 2
    check(".sh count=2", 'BOOT_BLOCK_COUNT=2' in sh)

    # 两个正常设备
    csv = """\
#===DEVICES===
flash0, 4096, ${CONFIG_SYS_TEXT_SIZE}/4096, 1, 4, 0
ext, 4096, 512, 1, 256, 1
#===PARTITIONS===
root, flash0, 0, 64
rest, flash0, auto, FILL
ext_root, ext, 0, FILL
"""
    rc, inc, sh, err = run_gen(csv, DEFAULT_AUTOCONF)
    check("双设备双分区 → 正常", rc == 0)
    check("dev_num = 2", 'dev_num = 2' in inc)
    check("part_num = 3", 'part_num = 3' in inc)


# ============================================================
# 主入口
# ============================================================

if __name__ == '__main__':
    print("=" * 60)
    print("gen_partition_table.py 测试套件")
    print("=" * 60)

    test_1_basic_correctness()
    test_2_expressions()
    test_3_auto()
    test_4_fill()
    test_5_driver()
    test_6_validation()
    test_7_edge_cases()

    print("\n" + "=" * 60)
    total = PASS + FAIL
    if FAIL == 0:
        print(f"结果: 全部 {PASS} 通过 ✓")
    else:
        print(f"结果: {PASS}/{total} 通过, {FAIL}/{total} 失败 ✗")
    print("=" * 60)
    sys.exit(0 if FAIL == 0 else 1)
