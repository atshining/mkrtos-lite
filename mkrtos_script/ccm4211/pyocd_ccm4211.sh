#!/bin/bash
# pyocd wrapper — 注册 CCM4211 target 后调用 pyocd
# 用法: 和 pyocd 完全一样，只是 target 名可以用 ccm4211
#
#   ./pyocd_ccm4211.sh flash --target ccm4211 -M under-reset -f 200000 <firmware>
#   ./pyocd_ccm4211.sh list --targets | grep ccm

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"

# 通过 PYTHONSTARTUP 在 pyocd 启动前注入 target 注册
export PYTHONSTARTUP="${SCRIPT_DIR}/ccm4211_target.py"

# 自动注册
python3 -c "
import sys
sys.path.insert(0, '${SCRIPT_DIR}')
from ccm4211_target import register
register()
print('CCM4211 target registered', file=__import__('sys').stderr)
" 2>&1

# 用 subprocess 调用 pyocd（因为需要同进程）
python3 -c "
import sys
sys.path.insert(0, '${SCRIPT_DIR}')
from ccm4211_target import register
register()

# 然后调用 pyocd
from pyocd.__main__ import main
sys.argv[1:] = sys.argv[1:]  # skip wrapper script
main()
" "$@"
