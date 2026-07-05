#!/usr/bin/env python3
"""
module_pack.py — 内核模块打包工具

读取模块 ELF 文件, 提取段边界 + 外部符号 → 生成 mk_module_header_t
+ name_table → 拼接为 .mod 文件 (header + name_table + .text + .data).

对标 Linux modpost + objcopy 流程，但适用于 XIP 嵌入式场景。

用法:
    module_pack.py <elf_path> <bin_path> <output_path> <module_name>

示例:
    module_pack.py hello.elf hello.bin hello.mod hello

依赖:
    arm-none-eabi-readelf (或 llvm-readelf)
    arm-none-eabi-objcopy
"""

import os
import re
import struct
import subprocess
import sys
from collections import OrderedDict


# ---------------------------------------------------------------------------
# 常量
# ---------------------------------------------------------------------------

MAGIC       = b"MKRMOD."
HEADER_SIZE = 128    # mk_module_header_t 大小
NAME_MAX    = 32

CROSS_PREFIX = os.environ.get("CROSS_COMPILE_NAME", "arm-none-eabi-")
READELF = f"{CROSS_PREFIX}readelf"


# ---------------------------------------------------------------------------
# ELF 解析 — 通过 readelf 输出
# ---------------------------------------------------------------------------

def run_readelf_syms(elf_path):
    """运行 readelf -s -W, 返回 stdout 行列表"""
    try:
        result = subprocess.run(
            [READELF, "-s", "-W", elf_path],
            capture_output=True, text=True, check=True
        )
        return result.stdout.splitlines()
    except subprocess.CalledProcessError as e:
        print(f"Error running {READELF}: {e.stderr}", file=sys.stderr)
        sys.exit(1)
    except FileNotFoundError:
        # fallback to host readelf (may work if elf is ARM but symbols are readable)
        print(f"Warning: {READELF} not found, trying 'readelf'", file=sys.stderr)
        try:
            result = subprocess.run(
                ["readelf", "-s", "-W", elf_path],
                capture_output=True, text=True, check=True
            )
            return result.stdout.splitlines()
        except Exception:
            print("Error: no readelf available", file=sys.stderr)
            sys.exit(1)


def parse_symbols(lines, module_name):
    """
    解析 readelf 符号表输出.

    返回:
        symbols:    { name: (value, size, shndx) }
        sections:   { name: (value, size) }  — 段符号
    """
    symbols = {}
    sections = {}

    # readelf -s -W 格式:
    # Symbol table '.symtab' contains N entries:
    #    Num:    Value  Size Type    Bind   Vis      Ndx Name
    #      0: 00000000     0 NOTYPE  LOCAL  DEFAULT  UND
    #      1: 00000000     0 SECTION LOCAL  DEFAULT    1

    in_table = False
    for line in lines:
        line = line.strip()
        if not line:
            continue

        # 检测符号表开头
        if "Symbol table" in line and "contains" in line:
            in_table = True
            continue
        if not in_table:
            continue
        # 跳过标题行
        if line.startswith("Num:") or line.startswith("Num "):
            continue

        # 解析符号行:  Num: Value Size Type Bind Vis Ndx Name
        # 使用冒号 + 空白分割
        parts = re.split(r'\s+', line)
        # 期望字段: index, value, size, type, bind, vis, ndx, name...
        if len(parts) < 8:
            continue

        try:
            # 移除 index 后的冒号
            num = parts[0].rstrip(":")
            value = int(parts[1], 16)
            size  = int(parts[2])
            typ   = parts[3]
            bind  = parts[4]
            ndx   = parts[6]
            name  = " ".join(parts[7:]) if len(parts) > 7 else ""
        except (ValueError, IndexError):
            continue

        # 跳过空名称
        if not name:
            continue

        # 收集段符号 (type=SECTION)
        if typ == "SECTION":
            sections[name] = (value, size)
            continue

        # 收集普通符号
        # shndx: UND=外部, ABS=绝对, 数字=段索引
        try:
            shndx_int = int(ndx)
        except ValueError:
            shndx_str = ndx
        else:
            shndx_str = ndx

        symbols[name] = {
            "value": value,
            "size":  size,
            "type":  typ,
            "bind":  bind,
            "shndx": shndx_str,
        }

    return symbols, sections


def find_module_symbols(elf_path, module_name):
    """
    全面提取模块需要的符号信息.

    返回:
        - init_off / exit_off
        - text_start / data_start
        - got_start / got_end
        - rel_start / rel_end
        - name_table entries
        - text_size / data_size / bss_size
    """
    lines = run_readelf_syms(elf_path)
    symbols, _sections_sym = parse_symbols(lines, module_name)

    init_off   = 0
    exit_off   = 0
    text_start = 0
    data_start = 0
    got_start  = 0
    got_end    = 0
    rel_start  = 0
    rel_end    = 0
    text_size  = 0
    data_size  = 0
    bss_size   = 0

    # 从符号中提取段边界
    for name, info in symbols.items():
        if name == "__text_start__":
            text_start = info["value"]
        elif name == "__data_start__":
            data_start = info["value"]
        elif name == "__got_start__":
            got_start = info["value"]
        elif name == "__got_end__":
            got_end = info["value"]
        elif name == "__rel_start__":
            rel_start = info["value"]
        elif name == "__rel_end__":
            rel_end = info["value"]
        elif name == "__data_end__":
            pass
        elif name == "__bss_end__":
            bss_size = info["value"]

    # 从符号中计算 data 段总大小 (包括 .data + .got.plt + ...)
    if "__data_end__" in symbols and data_start > 0:
        data_end = symbols["__data_end__"]["value"]
        if data_end > data_start:
            data_size = data_end - data_start

    # 从 readelf -S 获取真实段大小
    sec_sizes, sec_vmas = parse_section_sizes(elf_path, need_vma=True)
    if sec_sizes.get(".text", 0) > 0:
        text_size = sec_sizes[".text"]
    bss_size = sec_sizes.get(".bss", 0)

    # data: 从 .data VMA 到所有 WA 段末尾 (不含 .bss NOLOAD)
    if ".data" in sec_vmas:
        data_vma_start = sec_vmas[".data"]
        data_end = data_vma_start
        for name, vma in sec_vmas.items():
            if name in (".bss",):
                continue
            if vma >= data_vma_start:
                end = vma + sec_sizes.get(name, 0)
                if end > data_end:
                    data_end = end
        data_size = data_end - data_vma_start
        data_offset = data_vma_start
    else:
        data_offset = text_size  # fallback

    # 修正 data_start 为 .data VMA (而非 __data_start__ 符号, 后者可能指向 LOAD 边界)
    if ".data" in sec_vmas:
        data_start = sec_vmas[".data"]

    # 修正 got_start/got_end (可能来自 __got_start__ 符号, 修正为相对 data_start)
    if got_start > 0 and data_start > 0:
        got_start -= data_start
        got_end   -= data_start

    # rel 段位置改用 readelf -S 中的 .rel.dyn + .rel.data
    if ".rel.dyn" in sec_vmas:
        rel_start = sec_vmas[".rel.dyn"] - text_start
        rel_end   = rel_start + sec_sizes.get(".rel.dyn", 0)
    if ".rel.data" in sec_vmas:
        rs = sec_vmas[".rel.data"] - text_start
        re = rs + sec_sizes.get(".rel.data", 0)
        if rs < rel_start:
            rel_start = rs
        if re > rel_end:
            rel_end = re

    # 计算 .text 总大小 (含 .rodata, .rel)
    # .text 段和 .data 段在链接脚本中连续排列，因此 text_size = data_start
    if text_size == 0 and data_start > 0:
        text_size = data_start

    # 查找 init/exit: 模块自身的 LOCAL 函数, 排除全局别名 (stub .set 等)
    for name, info in symbols.items():
        if info.get("bind") != "LOCAL":
            continue
        if name.endswith("_init") and info["shndx"] != "UND":
            init_off = info["value"] - text_start
        elif name.endswith("_exit") and info["shndx"] != "UND":
            exit_off = info["value"] - text_start

    # 查找所有 SHN_UNDEF 符号 → 构建 name_table
    undef_symbols = []
    for name, info in symbols.items():
        if info["shndx"] == "UND" and info["bind"] == "GLOBAL":
            # 需要找到这个符号对应的 GOT 条目偏移
            # GOT 条目偏移 = 符号在 GOT 表中的位置 * 4 + GOT 基址
            # 但 readelf 只给 value, 需要从 .rel 段解析实际 GOT 偏移
            undef_symbols.append((name, info["value"]))

    # 从 rel 段获取 GOT 偏移（通过 readelf -r）
    got_entries = parse_relocations(elf_path, text_start)
    # 从 .text 字面量读取 R_ARM_GOT_BREL 的 GOT 偏移（内核全局变量）
    got_brel = parse_got_brel_literals(elf_path, symbols)

    # 构建 name_table: 外部符号 → GOT 偏移
    name_table_entries = []
    # 优先: GOT_BREL 字面量 (内核全局变量, 偏移相对 GOT 起点)
    for sym_name, got_off in got_brel.items():
        name_table_entries.append({"name": sym_name, "got_offset": got_off})
    for sym_name, _ in undef_symbols:
        if sym_name in got_brel:
            continue
        if sym_name in got_entries:
            raw_off = got_entries[sym_name]
            if raw_off >= 0:
                # GOT entry in data: offset relative to data_start
                got_off = raw_off - data_start
            else:
                # THM_CALL in text: offset is text call site (negative)
                got_off = raw_off  # keep negative
            name_table_entries.append({
                "name": sym_name,
                "got_offset": got_off
            })
        else:
            found = False
            for rel_name, raw_abs in got_entries.items():
                if sym_name in rel_name or rel_name in sym_name:
                    if raw_abs >= 0:
                        got_off = raw_abs - data_start
                    else:
                        got_off = raw_abs
                    name_table_entries.append({
                        "name": sym_name,
                        "got_offset": got_off
                    })
                    found = True
                    break
            if not found:
                print(f"Warning: unresolved symbol '{sym_name}' has no relocation",
                      file=sys.stderr)

    # 按符号名排序
    name_table_entries.sort(key=lambda e: e["name"])

    return {
        "init_off": init_off,
        "exit_off": exit_off,
        "text_start": text_start,
        "data_start": data_start,
        "got_start": got_start,
        "got_end": got_end,
        "rel_start": rel_start,
        "rel_end": rel_end,
        "data_offset": data_offset,  # binary offset where data starts
        "text_size": text_size,
        "data_size": data_size,
        "bss_size": bss_size,
        "name_table_entries": name_table_entries,
    }


def parse_relocations(elf_path, text_start):
    """
    解析重定位表, 提取 { sym_name: got_offset } 映射.

    处理两种重定位:
    - .rel.data / .rel.dyn: R_ARM_JUMP_SLOT / R_ARM_GLOB_DAT (GOT entry)
    - .rel.text: R_ARM_THM_CALL (direct BL call — 用于简单模块)

    got_offset 相对于 data 段起始 (即 ram_base)。
    """
    try:
        result = subprocess.run(
            [READELF, "-r", "-W", elf_path],
            capture_output=True, text=True, check=True
        )
    except (subprocess.CalledProcessError, FileNotFoundError):
        try:
            result = subprocess.run(
                ["readelf", "-r", "-W", elf_path],
                capture_output=True, text=True, check=True
            )
        except Exception:
            print("Warning: cannot read relocations", file=sys.stderr)
            return {}

    got_entries = {}
    in_rel_section = False
    rel_section_name = None

    for line in result.stdout.splitlines():
        line = line.strip()
        if not line:
            in_rel_section = False
            rel_section_name = None
            continue

        if "Relocation section" in line or "重定位节" in line:
            in_rel_section = True
            m = re.search(r"'([^']+)'", line)
            if m:
                rel_section_name = m.group(1)
            continue

        if not in_rel_section:
            continue

        if line.startswith("Offset") or line.startswith("偏移量"):
            continue

        parts = re.split(r'\s+', line)
        if len(parts) < 4:
            continue

        try:
            offset = int(parts[0], 16)
            r_type = parts[2] if len(parts) > 2 else ""
            sym_name = parts[-1] if len(parts) > 4 else ""
        except ValueError:
            continue

        if not sym_name:
            continue

        # .rel.dyn: JUMP_SLOT / GLOB_DAT → GOT entry
        if rel_section_name and ".rel.dyn" in rel_section_name:
            if r_type in ("R_ARM_JUMP_SLOT", "R_ARM_GLOB_DAT"):
                got_entries[sym_name] = offset

        # .rel.data: GOT entries
        if rel_section_name and ".rel.data" in rel_section_name:
            got_entries[sym_name] = offset

        # .rel.text: R_ARM_THM_CALL → 直接 BL 调用 (用负值标记)
        if rel_section_name and ".rel.text" in rel_section_name:
            if r_type == "R_ARM_THM_CALL":
                # 用负 offset 标记为 text 段调用 (调用点在 text 段内)
                got_entries[sym_name] = -offset

    return got_entries


def parse_section_sizes(elf_path, need_vma=False):
    """
    从 readelf -S 获取各段真实大小和 VMA。

    readelf -S -W 输出格式:
      [Nr] Name Type Addr Off Size ES Flg Lk Inf Al
      [ 1] .text PROGBITS 00000000 010000 000088 00 AX 0 0 4
    """
    try:
        result = subprocess.run(
            [READELF, "-S", "-W", elf_path],
            capture_output=True, text=True, check=True
        )
    except (subprocess.CalledProcessError, FileNotFoundError):
        try:
            result = subprocess.run(
                ["readelf", "-S", "-W", elf_path],
                capture_output=True, text=True, check=True
            )
        except Exception:
            if need_vma:
                return {}, {}
            return {}

    sizes = {}
    vmas = {}
    for line in result.stdout.splitlines():
        line = line.strip()
        if not line or line.startswith("There are") or line.startswith("节头") or line.startswith("Section"):
            continue
        # 格式: [N] Name Type Addr Off Size ES Flg ...
        m = re.match(r'\s*\[\s*\d+\]\s+(\S+)', line)
        if not m:
            continue
        name = m.group(1)
        # 用空格分割剩余部分: Type Addr Off Size ES Flg ...
        rest = line[m.end():].strip()
        parts = rest.split()
        if len(parts) >= 5:
            try:
                vma = int(parts[1], 16)   # Addr
                size = int(parts[3], 16)  # Size
                sizes[name] = size
                vmas[name] = vma
            except (ValueError, IndexError):
                pass
    if need_vma:
        return sizes, vmas
    return sizes


def parse_got_brel_literals(elf_path, symbols):
    """
    R_ARM_GOT_BREL 字面量值 = GOT 相对偏移 (用于内核全局变量)。
    从 ELF .text 段读取，返回 {sym_name: got_offset}
    """
    result = subprocess.run(["readelf", "-r", "-W", elf_path],
                            capture_output=True, text=True)
    brel = []
    in_sec = None
    for line in result.stdout.splitlines():
        line = line.strip()
        if "重定位节" in line or "Relocation section" in line:
            m = re.search(r"'([^']+)'", line)
            in_sec = m.group(1) if m else None
            continue
        if not in_sec or not line or line.startswith("偏移量") or line.startswith("Offset"):
            continue
        parts = line.split()
        if len(parts) < 5:
            continue
        try:
            off = int(parts[0], 16)
            rtype = parts[2]
            sname = parts[-1]
        except (ValueError, IndexError):
            continue
        if ".rel.text" in in_sec and rtype == "R_ARM_GOT_BREL" and sname:
            if sname in symbols and symbols[sname].get("shndx") == "UND":
                brel.append((off, sname))
    if not brel:
        return {}

    result = subprocess.run(["readelf", "-x", ".text", elf_path],
                            capture_output=True, text=True)
    txt = {}
    for line in result.stdout.splitlines():
        m = re.match(r'0x([0-9a-fA-F]+)\s+([0-9a-fA-F ]+)', line.strip())
        if m:
            vma = int(m.group(1), 16)
            hs = m.group(2).replace(" ", "")
            for i in range(0, len(hs), 2):
                if i + 2 <= len(hs):
                    txt[vma + i // 2] = int(hs[i:i+2], 16)

    got_brel = {}
    for text_off, sym_name in brel:
        val = 0
        for i in range(4):
            val |= txt.get(text_off + i, 0) << (i * 8)
        if val > 0:
            got_brel[sym_name] = val
    return got_brel


# ---------------------------------------------------------------------------
# .mod 文件生成
# ---------------------------------------------------------------------------

def build_name_table(entries):
    """
    构建 name_table 二进制数据:
      [uint32_t count] [mk_mod_name_entry_t entries[count]] [string_pool]

    mk_mod_name_entry_t: { uint32_t got_offset; uint32_t name_offset; }
    """
    count = len(entries)

    # 构建 string_pool
    string_pool = b""
    for e in entries:
        name_bytes = e["name"].encode("utf-8") + b"\x00"
        e["_name_offset"] = len(string_pool)
        string_pool += name_bytes

    # 序列化
    data = struct.pack("<I", count)  # count

    for e in entries:
        data += struct.pack("<iI", e["got_offset"], e["_name_offset"])

    data += string_pool

    return data, len(data)


def write_module(output_path, module_name, info, bin_data, module_version):
    """
    写入 .mod 文件:
      [header (128 bytes)] [name_table] [.text + .data (from .bin)]

    偏移计算:
      - header:      0
      - name_table:  HEADER_SIZE
      - text:        HEADER_SIZE + name_table_size
      - data:        HEADER_SIZE + name_table_size + text_offset_in_bin

    注意: .bin 由 objcopy 从 .elf 生成, 顺序已由链接脚本固定:
      .text (含 .rel) → .data (含 GOT)
    """
    name_table_data, name_table_size = build_name_table(info["name_table_entries"])
    # debug: verify name_table integrity
    print(f"  DEBUG name_table: len={len(name_table_data)} size_field={name_table_size} "
          f"hex={name_table_data.hex()} entries={len(info['name_table_entries'])}")

    # .bin 数据: .text + .data (按链接脚本顺序)
    # text 在 bin 中从 offset 0 开始, data 跟在后面
    # bin 中 text 和 data 是连续的, 因此:
    text_size = info["text_size"]
    data_size = info["data_size"]
    bss_size  = info["bss_size"]

    # .bin 含所有 ALLOC 段 (text + 中间段 + data + got.plt 等)
    # 取 text 起始到 data 结束的完整范围
    bin_data_offset = info["data_offset"]
    total_bin = bin_data_offset + data_size
    text_data_bin = bin_data[:total_bin]

    # 填充 header — 使用 struct.pack 直接构建, 避免 bytearray 截断问题
    name_enc = module_name.encode("utf-8")[:NAME_MAX - 1]
    name_padded = name_enc + b'\x00' * (NAME_MAX - len(name_enc))
    header = struct.pack("<8s32s15I7I",
        MAGIC,                          # magic[8]       offset 0
        name_padded,                    # name[32]       offset 8
        module_version,                 # version         offset 40
        text_size,                      # text_size       offset 44
        data_size,                      # data_size       offset 48
        bss_size,                       # bss_size        offset 52
        name_table_size,                # name_table_size offset 56
        0,                              # text_offset     offset 60
        bin_data_offset,                # data_offset     offset 64
        info["got_start"],              # got_start       offset 68
        info["got_end"],                # got_end         offset 72
        info["rel_start"],              # rel_start       offset 76
        info["rel_end"],                # rel_end         offset 80
        info["text_start"],             # text_start      offset 84
        info["data_start"],             # data_start      offset 88
        info["init_off"],               # init_off        offset 92
        info["exit_off"],               # exit_off        offset 96
        0, 0, 0, 0, 0, 0, 0           # reserved[7]     offset 100-127
    )

    # 写入输出
    assert len(header) == HEADER_SIZE, f"BUG: header len={len(header)} != {HEADER_SIZE}"
    with open(output_path, "wb") as f:
        f.write(header)
        pos_after_hdr = f.tell()
        f.write(name_table_data)
        pos_after_nt  = f.tell()
        f.write(text_data_bin)
        pos_after_all = f.tell()
    print(f"  file_pos: after_hdr={pos_after_hdr} after_nt={pos_after_nt} after_all={pos_after_all}")

    print(f"module_pack: {output_path} ({os.path.getsize(output_path)} bytes)")
    print(f"  text={text_size} data={data_size} bss={bss_size}")
    print(f"  name_table={name_table_size} ({len(info['name_table_entries'])} symbols)")
    print(f"  init_off=0x{info['init_off']:x} exit_off=0x{info['exit_off']:x}")
    for e in info["name_table_entries"]:
        print(f"    {e['name']} -> GOT+0x{e['got_offset']:x}")


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------

def main():
    import argparse

    parser = argparse.ArgumentParser(
        description="Pack a kernel module ELF into a .mod file for mkrtos-lite")
    parser.add_argument("elf", help="Module ELF file")
    parser.add_argument("bin", help="Module raw binary (objcopy output)")
    parser.add_argument("output", help="Output .mod file path")
    parser.add_argument("name", help="Module name (max 32 chars)")
    parser.add_argument("--version", type=lambda x: int(x, 0), default=1,
                        help="Kernel version number (vermagic, e.g. 0x000100)")
    args = parser.parse_args()

    elf_path       = args.elf
    bin_path       = args.bin
    output_path    = args.output
    module_name    = args.name
    module_version = args.version

    # 检查输入
    if not os.path.exists(elf_path):
        print(f"Error: {elf_path} not found", file=sys.stderr)
        sys.exit(1)
    if not os.path.exists(bin_path):
        print(f"Error: {bin_path} not found", file=sys.stderr)
        sys.exit(1)

    # 读取 .bin
    with open(bin_path, "rb") as f:
        bin_data = f.read()

    # 解析 ELF 符号
    info = find_module_symbols(elf_path, module_name)

    # 生成 .mod
    write_module(output_path, module_name, info, bin_data, module_version)
    print(f"  vermagic=0x{module_version:x}")


if __name__ == "__main__":
    main()
