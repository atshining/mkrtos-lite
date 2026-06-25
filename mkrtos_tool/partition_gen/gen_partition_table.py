#!/usr/bin/env python3
"""分区表代码生成器

从 CSV 分区配置文件生成：
  - partition_table.inc  : C 初始化器（保留 CONFIG_ 宏引用），由 start.c #include
  - partition_vars.sh    : shell 变量（计算为实际数值），由 package_img.sh source

CSV 配置通过 ${CONFIG_XXX} 引用 Kconfig 宏，
脚本从 build/autoconf.h 解析实际值。
"""

import argparse
import re
import os
import sys
from datetime import datetime


# ============================================================
# autoconf.h 解析
# ============================================================

def parse_autoconf(path):
    """解析 autoconf.h，提取 #define CONFIG_XXX 宏。

    Returns:
        dict: { "CONFIG_SYS_TEXT_SIZE": 0x100000, ... }
    """
    defines = {}
    pattern = re.compile(r'^#define\s+(CONFIG_\w+)\s+(.+)$')

    try:
        with open(path, 'r') as f:
            for line in f:
                m = pattern.match(line.strip())
                if m:
                    name = m.group(1)
                    value_str = m.group(2).strip()
                    value_str = re.sub(r'\s*//.*$', '', value_str).strip()
                    try:
                        if value_str.startswith('0x') or value_str.startswith('0X'):
                            defines[name] = int(value_str, 16)
                        else:
                            defines[name] = int(value_str, 0)
                    except ValueError:
                        pass
    except FileNotFoundError:
        print(f"Error: autoconf.h not found at {path}", file=sys.stderr)
        sys.exit(1)

    return defines


# ============================================================
# 表达式处理
# ============================================================

def to_c_expr(csv_value, kconfig=None, line_hint=""):
    """将 CSV 中的表达式转换为 C 代码中的表达式。

    ${CONFIG_XXX}/4096  →  CONFIG_XXX / 4096
    ${CONFIG_XXX}       →  CONFIG_XXX
    0x1000              →  0x1000
    4096                →  4096
    """
    if kconfig:
        _check_unknown_macros(csv_value, kconfig, line_hint)
    # 替换 ${CONFIG_XXX} → CONFIG_XXX
    result = re.sub(r'\$\{(CONFIG_\w+)\}', r'\1', csv_value)
    return result


def _check_unknown_macros(csv_value, kconfig, line_hint=""):
    """检查 CSV 值中是否引用了未知的 Kconfig 宏。"""
    for m in re.finditer(r'\$\{(CONFIG_\w+)\}', csv_value):
        name = m.group(1)
        if name not in kconfig:
            hint = f" (line: {line_hint})" if line_hint else ""
            print(f"Error: unknown Kconfig macro '{name}'{hint}", file=sys.stderr)
            sys.exit(1)


def to_int_value(csv_value, kconfig, line_hint=""):
    """将 CSV 中的表达式计算为整数。

    ${CONFIG_XXX}/4096  →  (kconfig[CONFIG_XXX] // 4096)
    0x2000              →  8192
    4096                →  4096
    FILL/DRIVER/auto    →  None (无法计算)
    """
    csv_value = csv_value.strip()

    if csv_value in ('auto', 'FILL', 'DRIVER'):
        return None

    _check_unknown_macros(csv_value, kconfig, line_hint)

    # 替换 ${CONFIG_XXX} 为整数值，然后 eval
    try:
        resolved = re.sub(
            r'\$\{(CONFIG_\w+)\}',
            lambda m: str(kconfig[m.group(1)]),
            csv_value
        )
        # 安全检查：0x... 和其他 hex 会被匹配为合法
        safe = re.sub(r'[0-9a-fA-FxX()+\-*/% ]', '', resolved)
        if safe:
            print(f"Error: unresolved tokens in '{csv_value}': '{safe}'{f' (line: {line_hint})' if line_hint else ''}",
                  file=sys.stderr)
            return None
        return int(eval(resolved, {"__builtins__": {}}))
    except (KeyError, SyntaxError, ZeroDivisionError, NameError) as e:
        print(f"Error: cannot evaluate '{csv_value}': {e}{f' (line: {line_hint})' if line_hint else ''}",
              file=sys.stderr)
        sys.exit(1)


# ============================================================
# CSV 解析
# ============================================================

class Device:
    def __init__(self, name, block_size, block_count_c, block_count_int,
                 read_size, write_size, dev_idx, driver=False):
        self.name = name
        self.block_size = int(block_size)
        self.block_count_c = block_count_c      # C 表达式
        self.block_count_int = block_count_int  # 整数值，DRIVER时为None
        self.read_size = int(read_size)
        self.write_size = int(write_size)
        self.dev_idx = int(dev_idx)
        self.driver = driver  # True 表示 DRIVER 模式


class Partition:
    def __init__(self, name, dev_name, start_c, start_int,
                 count_c, count_int, fill=False):
        self.name = name
        self.dev_name = dev_name
        self.start_c = start_c      # C 表达式
        self.start_int = start_int  # 整数值
        self.count_c = count_c      # C 表达式
        self.count_int = count_int  # 整数值，FILL时为None
        self.fill = fill            # True 表示 FILL 模式


def parse_csv(path, kconfig):
    """解析 CSV 分区配置文件。

    Returns:
        (devices: list[Device], partitions: list[Partition])
    """
    devices = []
    partitions = []
    section = None

    try:
        with open(path, 'r') as f:
            lines = f.readlines()
    except FileNotFoundError:
        print(f"Error: CSV file not found at {path}", file=sys.stderr)
        sys.exit(1)

    line_no = 0
    for raw_line in lines:
        line_no += 1
        line = raw_line.strip()

        if not line:
            continue

        if line == '#===DEVICES===':
            section = 'devices'
            continue
        if line == '#===PARTITIONS===':
            section = 'partitions'
            continue

        if line.startswith('#'):
            continue

        if section is None:
            print(f"Warning: line {line_no}: data before any section, skipping: {line}",
                  file=sys.stderr)
            continue

        fields = [f.strip() for f in line.split(',')]

        if section == 'devices':
            if len(fields) < 6:
                print(f"Error: line {line_no}: device requires 6 fields, got {len(fields)}",
                      file=sys.stderr)
                sys.exit(1)
            name, block_size, block_count_fmt, read_size, write_size, dev_idx = fields[:6]

            bs_int = to_int_value(block_size, kconfig, str(line_no))
            if bs_int is None:
                print(f"Error: line {line_no}: cannot evaluate block_size '{block_size}'",
                      file=sys.stderr)
                sys.exit(1)

            driver = (block_count_fmt == 'DRIVER')
            if driver:
                bc_c = "0"
                bc_int = None
            else:
                bc_c = to_c_expr(block_count_fmt, kconfig, str(line_no))
                bc_int = to_int_value(block_count_fmt, kconfig, str(line_no))
                if bc_int is None:
                    print(f"Error: line {line_no}: cannot evaluate block_count '{block_count_fmt}'",
                          file=sys.stderr)
                    sys.exit(1)

            devices.append(Device(
                name=name, block_size=bs_int,
                block_count_c=bc_c, block_count_int=bc_int,
                read_size=read_size, write_size=write_size,
                dev_idx=dev_idx, driver=driver,
            ))

        elif section == 'partitions':
            if len(fields) < 4:
                print(f"Error: line {line_no}: partition requires 4 fields, got {len(fields)}",
                      file=sys.stderr)
                sys.exit(1)
            name, dev_name, start_fmt, count_fmt = fields[:4]

            # --- start_block ---
            if start_fmt == 'auto':
                prev = None
                for p in reversed(partitions):
                    if p.dev_name == dev_name:
                        prev = p
                        break
                if prev is None:
                    print(f"Error: line {line_no}: 'auto' start_block but no previous "
                          f"partition on device '{dev_name}'", file=sys.stderr)
                    sys.exit(1)
                start_c = f"({prev.start_c}) + ({prev.count_c})"
                if prev.start_int is not None and prev.count_int is not None:
                    start_int = prev.start_int + prev.count_int
                else:
                    start_int = None
            else:
                start_c = to_c_expr(start_fmt, kconfig, str(line_no))
                start_int = to_int_value(start_fmt, kconfig, str(line_no))
                if start_int is None:
                    print(f"Error: line {line_no}: cannot evaluate start_block '{start_fmt}'",
                          file=sys.stderr)
                    sys.exit(1)

            # --- block_count ---
            fill = (count_fmt == 'FILL')
            if fill:
                dev = next((d for d in devices if d.name == dev_name), None)
                if dev is None:
                    print(f"Error: line {line_no}: device '{dev_name}' not found",
                          file=sys.stderr)
                    sys.exit(1)
                if dev.driver:
                    # DRIVER 设备上的 FILL：运行时确定
                    count_c = "0"
                    count_int = None
                else:
                    # 正常设备的 FILL：total - accumulated_start
                    # C: CONFIG_SYS_TEXT_SIZE / 4096 - (start_expr)
                    if dev_name == 'flash0':
                        count_c = f"CONFIG_SYS_TEXT_SIZE / 4096 - ({start_c})"
                        if dev.block_count_int is not None and start_int is not None:
                            count_int = dev.block_count_int - start_int
                        else:
                            count_int = None
                    else:
                        count_c = f"{dev.block_count_c} - ({start_c})"
                        if dev.block_count_int is not None and start_int is not None:
                            count_int = dev.block_count_int - start_int
                        else:
                            count_int = None
            else:
                count_c = to_c_expr(count_fmt, kconfig, str(line_no))
                count_int = to_int_value(count_fmt, kconfig, str(line_no))
                if count_int is None:
                    print(f"Error: line {line_no}: cannot evaluate block_count '{count_fmt}'",
                          file=sys.stderr)
                    sys.exit(1)

            partitions.append(Partition(
                name=name, dev_name=dev_name,
                start_c=start_c, start_int=start_int,
                count_c=count_c, count_int=count_int,
                fill=fill,
            ))

    return devices, partitions


# ============================================================
# 验证
# ============================================================

def validate(devices, partitions):
    """验证设备和分区配置。"""
    errors = []

    dev_names = [d.name for d in devices]
    if len(dev_names) != len(set(dev_names)):
        errors.append("duplicate device names detected")

    dev_indices = [d.dev_idx for d in devices]
    if len(dev_indices) != len(set(dev_indices)):
        errors.append("duplicate device indices detected")

    part_names = [p.name for p in partitions]
    if len(part_names) != len(set(part_names)):
        errors.append("duplicate partition names detected")

    if len(devices) > 2:
        errors.append(f"too many devices ({len(devices)} > FLASH_DEV_MAX=2)")

    if len(partitions) > 16:
        errors.append(f"too many partitions ({len(partitions)} > FLASH_PART_MAX=16)")

    for p in partitions:
        if p.dev_name not in dev_names:
            errors.append(f"partition '{p.name}' references unknown device '{p.dev_name}'")

    # 数值范围验证（仅对可计算的）
    for p in partitions:
        dev = next((d for d in devices if d.name == p.dev_name), None)
        if dev is None or dev.driver or p.fill:
            continue
        if p.start_int is not None and p.count_int is not None and dev.block_count_int is not None:
            if p.start_int + p.count_int > dev.block_count_int:
                errors.append(
                    f"partition '{p.name}' exceeds device '{p.dev_name}': "
                    f"start={p.start_int} + count={p.count_int} > "
                    f"device_blocks={dev.block_count_int}"
                )

    # 重叠检查（仅对可计算的同一设备分区）
    for i, p1 in enumerate(partitions):
        for p2 in partitions[i + 1:]:
            if p1.dev_name != p2.dev_name:
                continue
            if None in (p1.start_int, p1.count_int, p2.start_int, p2.count_int):
                continue
            end1 = p1.start_int + p1.count_int
            end2 = p2.start_int + p2.count_int
            if p1.start_int < end2 and p2.start_int < end1:
                errors.append(
                    f"partition '{p1.name}' and '{p2.name}' overlap on device '{p1.dev_name}'"
                )

    if errors:
        for e in errors:
            print(f"Validation error: {e}", file=sys.stderr)
        sys.exit(1)


# ============================================================
# 代码生成
# ============================================================

def generate_inc(devices, partitions):
    """生成 partition_table.inc 内容（C 初始化器，保留 CONFIG_ 宏）。"""
    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    lines = [
        "/* Auto-generated by gen_partition_table.py. DO NOT EDIT. */",
        "/* Source: mkrtos_configs/netduino2_partitions.csv */",
        f"/* Generated: {now} */",
        "{",
        "    .devs = {",
    ]

    for d in devices:
        bc_comment = "   /* DRIVER: keep driver-detected value */" if d.driver else ""
        lines.append("        {")
        lines.append(f'            .name       = "{d.name}",')
        lines.append(f"            .block_size = {d.block_size},")
        lines.append(f"            .block_count = {d.block_count_c},{bc_comment}")
        lines.append(f"            .read_size  = {d.read_size},")
        lines.append(f"            .write_size = {d.write_size},")
        lines.append(f"            .dev_idx    = {d.dev_idx},")
        lines.append("        },")

    lines.append("    },")
    lines.append(f"    .dev_num = {len(devices)},")
    lines.append("    .entries = {")

    for p in partitions:
        dev = next((d for d in devices if d.name == p.dev_name), None)
        dev_idx = dev.dev_idx if dev else 0

        if p.fill:
            if p.count_c == "0":
                comment = " /* FILL: runtime-determined */"
            else:
                comment = " /* FILL */"
        else:
            comment = ""

        lines.append(
            f"        {{ .name = \"{p.name}\", .dev_idx = {dev_idx}, "
            f".start_block = {p.start_c}, "
            f".block_count = {p.count_c} }},{comment}"
        )

    lines.append("    },")
    lines.append(f"    .part_num = {len(partitions)},")
    lines.append("}")

    return "\n".join(lines) + "\n"


def generate_sh(devices, partitions, kconfig):
    """生成 partition_vars.sh 内容（计算为实际数值）。"""
    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    lines = [
        "# Auto-generated by gen_partition_table.py. DO NOT EDIT.",
        "# Source: mkrtos_configs/netduino2_partitions.csv",
        f"# Generated: {now}",
        "",
        "# Flash 设备",
    ]

    for d in devices:
        n = d.name.replace('-', '_').upper()
        lines.append(f'{n}_NAME="{d.name}"')
        lines.append(f"{n}_BLOCK_SIZE={d.block_size}")
        if d.driver:
            lines.append(f"# {n}_BLOCK_COUNT is driver-detected at runtime")
            lines.append(f"{n}_BLOCK_COUNT=0")
        else:
            val = d.block_count_int if d.block_count_int is not None else 0
            lines.append(f"{n}_BLOCK_COUNT={val}")
        lines.append(f"{n}_READ_SIZE={d.read_size}")
        lines.append(f"{n}_WRITE_SIZE={d.write_size}")
        lines.append("")

    lines.append("# 分区")
    for p in partitions:
        n = p.name.upper().replace('-', '_')
        si = p.start_int if p.start_int is not None else 0
        ci = p.count_int if p.count_int is not None else 0
        if p.fill and p.count_int is None:
            lines.append(f"# {n}_START_BLOCK={si} (runtime count)")
        lines.append(f"{n}_START_BLOCK={si}")
        lines.append(f"{n}_BLOCK_COUNT={ci}")
        lines.append("")

    # 字节偏移
    lines.append("# 字节偏移（用于镜像打包）")
    flash0 = next((d for d in devices if d.name == 'flash0'), None)
    if flash0:
        bs = flash0.block_size
        for p in partitions:
            if p.dev_name != 'flash0':
                continue
            n = p.name.upper().replace('-', '_')
            si = p.start_int if p.start_int is not None else 0
            ci = p.count_int if p.count_int is not None else 0
            lines.append(f"{n}_BYTE_OFFSET=$(( {si} * {bs} ))")
            lines.append(f"{n}_BYTE_SIZE=$(( {ci} * {bs} ))")
        lines.append("")

    # 关键变量
    lines.append("# 关键变量（package_img.sh 使用）")
    if flash0:
        lines.append(f"BLOCK_SIZE={flash0.block_size}")
    for macro in ['CONFIG_BOOTSTRAP_TEXT_SIZE', 'CONFIG_KNL_TEXT_SIZE',
                  'CONFIG_APPFS_TEXT_SIZE', 'CONFIG_SYS_TEXT_SIZE']:
        if macro in kconfig:
            lines.append(f"{macro.replace('CONFIG_', '')}={kconfig[macro]}")

    return "\n".join(lines) + "\n"


# ============================================================
# 主入口
# ============================================================

def main():
    parser = argparse.ArgumentParser(
        description='从 CSV 分区配置生成 C 初始化器和 shell 变量文件')
    parser.add_argument('--csv', required=True,
                        help='CSV 分区配置文件路径')
    parser.add_argument('--autoconf', required=True,
                        help='build/autoconf.h 路径')
    parser.add_argument('--output-inc', required=True,
                        help='输出的 .inc 文件路径')
    parser.add_argument('--output-sh', required=True,
                        help='输出的 .sh 文件路径')
    args = parser.parse_args()

    kconfig = parse_autoconf(args.autoconf)
    print(f"Parsed {len(kconfig)} CONFIG_ macros from {args.autoconf}")

    devices, partitions = parse_csv(args.csv, kconfig)
    print(f"Parsed {len(devices)} device(s), {len(partitions)} partition(s) "
          f"from {args.csv}")

    validate(devices, partitions)
    print("Validation passed.")

    inc = generate_inc(devices, partitions)
    os.makedirs(os.path.dirname(args.output_inc), exist_ok=True)
    with open(args.output_inc, 'w') as f:
        f.write(inc)
    print(f"Generated: {args.output_inc}")

    sh = generate_sh(devices, partitions, kconfig)
    os.makedirs(os.path.dirname(args.output_sh), exist_ok=True)
    with open(args.output_sh, 'w') as f:
        f.write(sh)
    print(f"Generated: {args.output_sh}")


if __name__ == '__main__':
    main()
