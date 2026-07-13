#!/bin/bash
# =============================================================================
# CCM4211 固件下载 + 验证脚本 — pyOCD + DAPLink/CMSIS-DAP
# =============================================================================
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

# ---- 路径配置 ---------------------------------------------------------------
FLASH_SCRIPT="${SCRIPT_DIR}/ccm4211/ccm4211_flash.py"
VERIFY_PY="${SCRIPT_DIR}/ccm4211/verify_flash.py"

FLASH_BASE="0x14000000"
BOOTSEL="${PROJECT_DIR}/build/mkrtos_boot/boot_sel.bin"
BOOTSEL_ADDR="0x14000000"
BOOTSTRAP="${PROJECT_DIR}/build/mkrtos_boot/bootstrap.bin"
BOOTSTRAP_ADDR="0x14002000"
KERNEL="${PROJECT_DIR}/build/output/mkrtos.elf"
APPFILE="${PROJECT_DIR}/mkrtos_img/out/appfs.img"
APPFILE_ADDR="0x1410E000"

TARGET="cortex_m"
ERASE_FLAG=""

# ---- 帮助 ----
show_help() {
    cat <<EOF
CCM4211 固件下载 (pyOCD + DAPLink)
====================================
用法: $0 [bootsel|boot|kernel|appfs|all] [--erase]

子命令:
  (默认)   烧录 boot_sel + bootstrap + kernel + appfs (全部)
  bootsel  仅 boot_sel  (${BOOTSEL} → ${BOOTSEL_ADDR})
  boot     仅 bootstrap (${BOOTSTRAP} → ${BOOTSTRAP_ADDR})
  kernel   仅 kernel    (${KERNEL} 按 ELF)
  appfs    仅 appfs     (${APPFILE} → ${APPFILE_ADDR})
  all      同默认
  --erase  全片擦除后烧录
EOF
    exit 0
}

# ---- 参数 ----
MODE="all"
while [[ $# -gt 0 ]]; do
    case "$1" in
        bootsel|boot|kernel|appfs|all) MODE="$1"; shift ;;
        --erase) ERASE_FLAG="--chip"; shift ;;
        --probe) MODE="probe"; shift ;;
        -h|--help) show_help ;;
        *) echo "未知: $1"; show_help ;;
    esac
done

# ---- 检测 ----
echo "==> 检测调试器..."
pyocd list --probes 2>&1 | grep -E "Probe|Unique|DAPLink|CMSIS|STLink" || true
echo ""

if [[ "$MODE" == "probe" ]]; then
    pyocd cmd --target "${TARGET}" -M under-reset -f 200000 \
        --script "${FLASH_SCRIPT}" -c "init;" -c "status;" -c "exit;" 2>&1
    exit 0
fi

# ---- 检查固件 ----
check_file() {
    if [[ ! -f "$1" ]]; then
        echo "ERROR: $1 不存在，请先编译"; exit 1
    fi
    echo "  ✓ $(basename $1) ($(ls -lh "$1" | awk '{print $5}'))"
}

echo "==> 检查固件..."
case "${MODE}" in
    bootsel) check_file "${BOOTSEL}" ;;
    boot)    check_file "${BOOTSTRAP}" ;;
    kernel)  check_file "${KERNEL}" ;;
    appfs)   check_file "${APPFILE}" ;;
    all)     check_file "${BOOTSEL}"; check_file "${BOOTSTRAP}"; check_file "${KERNEL}"; check_file "${APPFILE}" ;;
esac
echo ""

# ---- 验证函数 ----
verify_bin() {
    # 每次 pyocd cmd 是新 session，不受 DAPLink 24-read 限制
    local addr="$1" file="$2" label="$3"
    local flash_val=$(pyocd cmd --target "${TARGET}" -M under-reset -f 200000 \
        --script "${SCRIPT_DIR}/ccm4211/ccm4211_debug.py" \
        -c "init;" -c "read32 ${addr};" -c "exit;" 2>/dev/null | grep "^[0-9a-fA-F]" | awk '{print $2}')
    # 文件前4字节转为 little-endian 32-bit 与 flash 读回值比较
    local file_val=$(python3 -c "import struct; print('0x{:08X}'.format(struct.unpack('<I', open('${file}','rb').read(4))[0]))")
    # 统一去 0x + 转小写比较
    flash_val="${flash_val#0x}"; flash_val="${flash_val,,}"
    file_val="${file_val#0x}"; file_val="${file_val,,}"
    if [ "${flash_val}" = "${file_val}" ]; then
        echo "  ✅ ${label} 验证通过 (0x${flash_val} @ ${addr})"
    else
        echo "  ❌ ${label} 验证失败! flash=0x${flash_val} file=0x${file_val}"
    fi
}

verify_kernel() {
    local KERN_ADDR=$(python3 -c "
from elftools.elf.elffile import ELFFile
elf=ELFFile(open('${KERNEL}','rb'))
for s in elf.iter_segments():
    if s.header.p_type=='PT_LOAD' and s.header.p_filesz>0:
        print(hex(s.header.p_vaddr)); break" 2>/dev/null)
    if [ -n "$KERN_ADDR" ]; then
        local flash_val=$(pyocd cmd --target "${TARGET}" -M under-reset -f 200000 \
            --script "${SCRIPT_DIR}/ccm4211/ccm4211_debug.py" \
            -c "init;" -c "read32 ${KERN_ADDR};" -c "exit;" 2>/dev/null | grep "^[0-9a-fA-F]" | awk '{print $2}')
        local file_val=$(python3 -c "
from elftools.elf.elffile import ELFFile
elf=ELFFile(open('${KERNEL}','rb'))
for s in elf.iter_segments():
    if s.header.p_type=='PT_LOAD' and s.header.p_filesz>0:
        print('0x{:08X}'.format(s.data()[:4][0]|(s.data()[1]<<8)|(s.data()[2]<<16)|(s.data()[3]<<24)))
        break")
        flash_val="${flash_val#0x}"; flash_val="${flash_val,,}"
        file_val="${file_val#0x}"; file_val="${file_val,,}"
        if [ "${flash_val}" = "${file_val}" ]; then
            echo "  ✅ Kernel 验证通过 (0x${flash_val} @ ${KERN_ADDR})"
        else
            echo "  ❌ Kernel 验证失败! flash=0x${flash_val} file=0x${file_val}"
        fi
    fi
}

# ---- 烧录 ----
PYOCD="pyocd flash --target ${TARGET} -M under-reset -f 200000 --script ${FLASH_SCRIPT}"

if [[ -n "${ERASE_FLAG}" ]]; then
    echo "==> ⚠ 全片擦除 SPI Flash (16MB)..."
    pyocd erase --target "${TARGET}" -M under-reset -f 200000 --script "${FLASH_SCRIPT}" --chip
    echo ""
fi

case "${MODE}" in
    bootsel)
        echo "==> 烧录 boot_sel → ${BOOTSEL_ADDR}..."
        ${PYOCD} -a "${BOOTSEL_ADDR}" "${BOOTSEL}"
        verify_bin "${BOOTSEL_ADDR}" "${BOOTSEL}" "boot_sel"
        ;;
    boot)
        echo "==> 烧录 bootstrap → ${BOOTSTRAP_ADDR}..."
        ${PYOCD} -a "${BOOTSTRAP_ADDR}" "${BOOTSTRAP}"
        verify_bin "${BOOTSTRAP_ADDR}" "${BOOTSTRAP}" "bootstrap"
        ;;
    kernel)
        echo "==> 烧录 Kernel..."
        ${PYOCD} "${KERNEL}"
        verify_kernel
        ;;
    appfs)
        echo "==> 烧录 appfs → ${APPFILE_ADDR}..."
        ${PYOCD} -a "${APPFILE_ADDR}" --format bin "${APPFILE}"
        verify_bin "${APPFILE_ADDR}" "${APPFILE}" "appfs"
        ;;
    all)
        echo "==> [1/4] boot_sel → ${BOOTSEL_ADDR}..."
        ${PYOCD} -a "${BOOTSEL_ADDR}" "${BOOTSEL}"
        verify_bin "${BOOTSEL_ADDR}" "${BOOTSEL}" "boot_sel"
        echo ""
        echo "==> [2/4] bootstrap → ${BOOTSTRAP_ADDR}..."
        ${PYOCD} -a "${BOOTSTRAP_ADDR}" "${BOOTSTRAP}"
        verify_bin "${BOOTSTRAP_ADDR}" "${BOOTSTRAP}" "bootstrap"
        echo ""
        echo "==> [3/4] Kernel..."
        ${PYOCD} "${KERNEL}"
        verify_kernel
        echo ""
        echo "==> [4/4] appfs → ${APPFILE_ADDR}..."
        ${PYOCD} -a "${APPFILE_ADDR}" --format bin "${APPFILE}"
        verify_bin "${APPFILE_ADDR}" "${APPFILE}" "appfs"
        ;;
esac

echo ""
echo "============================================"
echo "  下载完成!"
echo "============================================"
