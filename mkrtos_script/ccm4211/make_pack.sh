#!/bin/bash
# =============================================================================
# 创建 CCM4211 CMSIS-PACK (.pack 文件)
#
# 用法:
#   ./make_pack.sh
#
# 输出:
#   CCM4211_DFP.1.0.0.pack  — 可被 pyOCD 使用的设备支持包
# =============================================================================
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"

PDSC="${SCRIPT_DIR}/CCM4211_DFP.pdsc"
FLM="${SCRIPT_DIR}/ccm4211_spi_flash6_16M.FLM"
PACK_OUT="${SCRIPT_DIR}/CCM4211_DFP.1.0.0.pack"
TMPDIR="${SCRIPT_DIR}/.pack_tmp"

echo "==> 清理临时目录..."
rm -rf "${TMPDIR}"
mkdir -p "${TMPDIR}/Flash"

echo "==> 复制文件..."
cp "${PDSC}" "${TMPDIR}/"
cp "${FLM}" "${TMPDIR}/Flash/"

echo "==> 打包..."
cd "${TMPDIR}"
rm -f "${PACK_OUT}"
zip -r "${PACK_OUT}" ./*

echo "==> 清理..."
cd "${SCRIPT_DIR}"
rm -rf "${TMPDIR}"

echo "==> 完成: ${PACK_OUT}"
ls -lh "${PACK_OUT}"
echo ""
echo "下一步:"
echo "  pyocd pack install ${PACK_OUT}"
echo "  pyocd flash --target CCM4211 --pack ${PACK_OUT} <firmware.elf>"
