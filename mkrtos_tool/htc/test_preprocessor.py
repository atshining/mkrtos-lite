#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
HTC 预处理器测试套件

测试 #include, #define, #undef, 条件编译等预处理器功能。

用法: python3 test_preprocessor.py
"""

import sys
import os

# 确保可以导入 mkrtos_tool.htc
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))))

from mkrtos_tool.htc.compiler import HTCCompiler, CompileOptions, CompileResult
from mkrtos_tool.htc.common import ErrorCode, Level
from pathlib import Path

# ============================================================
# 测试框架
# ============================================================

_passed = 0
_failed = 0

# 所有 include 文件写入 /tmp/，因为 Preprocessor 的 include
# 搜索路径是输入文件的父目录，即 /tmp/
_INC = Path("/tmp")


def _check(name: str, condition: bool, detail: str = "") -> None:
    global _passed, _failed
    if condition:
        _passed += 1
        print(f"[PASS] {name}")
    else:
        _failed += 1
        msg = f"[FAIL] {name}"
        if detail:
            msg += f": {detail}"
        print(msg)


def _compile(src: str, tmp_name: str = "test_preprocessor") -> CompileResult:
    """将 HTS 源码写入临时文件并编译。"""
    input_path = _INC / f"htc_{tmp_name}.hts"
    input_path.parent.mkdir(parents=True, exist_ok=True)
    input_path.write_text(src, encoding="utf-8")
    output_path = _INC / f"htc_{tmp_name}.h"
    opts = CompileOptions(input_path=input_path, output_path=output_path)
    return HTCCompiler().compile(opts)


def _has_error(result: CompileResult, code: ErrorCode) -> bool:
    """检查 result 是否包含特定错误码。"""
    for d in result.diagnostics.diagnostics:
        if d.level == Level.ERROR and d.code == code:
            return True
    return False


# ============================================================
# 辅助：写 include 文件到 /tmp/
# ============================================================

def _write_inc(name: str, content: str) -> Path:
    p = _INC / name
    p.write_text(content, encoding="utf-8")
    return p


# ============================================================
# 测试用例
# ============================================================


def test_basic_input_no_directives():
    """基本源码（无预处理器指令）可直接编译。"""
    result = _compile("""
/ {
    model = "test";
};
""")
    _check("basic input no directives", result.ok)


def test_hash_include_root_level():
    """#include 在 root 级别引入文件。"""
    _write_inc("base.htsi", """
    soc {
        compatible = "test,soc";
    };
""")
    result = _compile("""
/ {
#include "base.htsi"
};
""", tmp_name="test_pp_inc_root")
    _check("#include root level", result.ok)


def test_include_inline_inside_block():
    """inline #include: soc 块内部引入。"""
    _write_inc("periph.htsi", """
    uart0: uart@0x1000 {
        compatible = "test,uart";
    };
""")
    result = _compile("""
/ {
    soc {
#include "periph.htsi"
    };
};
""", tmp_name="test_pp_inline")
    _check("#include inline inside block", result.ok)


def test_include_file_not_found():
    """不存在的 include 文件应报错。"""
    result = _compile("""
/ {
#include "nonexistent_xyz.htsi"
};
""", tmp_name="test_pp_notfound")
    _check("#include file not found",
           _has_error(result, ErrorCode.FILE_NOT_FOUND) or
           _has_error(result, ErrorCode.INCLUDE_ERROR))


def test_circular_include():
    """循环 include 检测（#include 在 root 外即 brace_depth=0 时才递归扫描）。"""
    _write_inc("circ_a.htsi", '#include "circ_b.htsi"\n')
    _write_inc("circ_b.htsi", '#include "circ_a.htsi"\n')
    # #include 必须放在 root 块外面 (brace_depth=0) 才走 _scan_include 递归扫描
    result = _compile("""
#include "circ_a.htsi"
/ {
};
""", tmp_name="test_pp_circular")
    _check("circular include detection",
           _has_error(result, ErrorCode.CIRCULAR_INCLUDE))


def test_define_and_macro_expansion():
    """#define 宏和展开: 字符串替换。"""
    result = _compile("""
#define MY_COMPAT "test,device"
/ {
    device {
        compatible = MY_COMPAT;
    };
};
""", tmp_name="test_pp_define")
    _check("#define and macro expansion", result.ok)


def test_undef_macro():
    """#undef 移除宏后 identifier 变为裸标识符（不报错，只是未展开）。"""
    # #undef 后 MY_VAL 不再是宏，prop = MY_VAL; 中 MY_VAL 变成普通标识符，
    # 解析和语义检查都会通过（不报错），这是正确行为。
    result = _compile("""
#define MY_VAL "hello"
#undef MY_VAL
/ {
    prop = MY_VAL;
};
""", tmp_name="test_pp_undef")
    # #undef 后 MY_VAL 被当作标识符解析，编译仍可成功
    _check("#undef macro (compilation succeeds)", result.ok)


def test_ifdef_takes_true_branch():
    """#ifdef 定义时走 true 分支。"""
    result = _compile("""
#define FEATURE_X 1
#ifdef FEATURE_X
/ {
    enabled {
        status = "okay";
    };
};
#else
/ {
    disabled {
        status = "disabled";
    };
};
#endif
""", tmp_name="test_pp_ifdef_true")
    _check("#ifdef takes true branch", result.ok)


def test_ifdef_takes_false_branch():
    """#ifdef 未定义时走 false 分支。"""
    result = _compile("""
#ifdef UNDEFINED_FEATURE
INVALID_SYNTAX_HERE
#else
/ {
    fallback {
        status = "okay";
    };
};
#endif
""", tmp_name="test_pp_ifdef_false")
    _check("#ifdef takes false branch", result.ok)


def test_ifndef():
    """#ifndef 未定义时走 true 分支。"""
    result = _compile("""
#ifndef NO_FEATURE
/ {
    active {
        status = "okay";
    };
};
#endif
""", tmp_name="test_pp_ifndef")
    _check("#ifndef undefined -> true branch", result.ok)


def test_define_with_endif_conditional():
    """#define / #ifdef / #endif 组合。"""
    result = _compile("""
#define ENABLE_UART 1
#ifdef ENABLE_UART
/ {
    uart {
        compatible = "uart";
        status = "okay";
    };
};
#endif
#ifdef ENABLE_SPI
/ {
    spi {
        compatible = "spi";
    };
};
#endif
""", tmp_name="test_pp_cond_combo")
    _check("conditional with define", result.ok)


def test_nested_include():
    """include 文件中的 include（嵌套）。"""
    _write_inc("nested_level2.htsi", """
    nested_dev: device@0x2000 {
        compatible = "test,nested";
    };
""")
    _write_inc("nested_level1.htsi", '#include "nested_level2.htsi"\n')
    result = _compile("""
/ {
#include "nested_level1.htsi"
};
""", tmp_name="test_pp_nested")
    _check("nested include", result.ok)


def test_comment_skip():
    """注释行不被当作指令处理。"""
    result = _compile("""
// #define SHOULD_NOT_EXIST 1
/ {
    model = "test";
};
""", tmp_name="test_pp_comment")
    _check("comment skip", result.ok)


def test_empty_include_file():
    """空 include 文件可正常处理。"""
    _write_inc("empty.htsi", "\n")
    result = _compile("""
/ {
#include "empty.htsi"
};
""", tmp_name="test_pp_empty")
    _check("empty include file", result.ok)


def test_multi_file_include_order():
    """多个 include 文件按顺序处理。"""
    _write_inc("first.htsi", """
    dev_a: device@0xA000 {
        compatible = "test,dev-a";
    };
""")
    _write_inc("second.htsi", """
    dev_b: device@0xB000 {
        compatible = "test,dev-b";
    };
""")
    result = _compile("""
/ {
#include "first.htsi"
#include "second.htsi"
};
""", tmp_name="test_pp_multi")
    _check("multi file include order", result.ok)


def test_if_elif_else_endif():
    """#if / #elif / #else / #endif 条件编译。"""
    result = _compile("""
#define PLATFORM 2
#if PLATFORM == 1
INVALID
#elif PLATFORM == 2
/ {
    correct {
        status = "okay";
    };
};
#else
INVALID2
#endif
""", tmp_name="test_pp_ifelif")
    _check("#if/#elif/#else/#endif", result.ok)


def test_preprocessor_preserves_content():
    """预处理器后文件仍有合法内容。"""
    result = _compile("""
/ {
    soc {
        device@0x1000 {
            compatible = "test,device";
            reg = <0x1000>;
            status = "okay";
        };
    };
};
""", tmp_name="test_pp_preserve")
    _check("preprocessor preserves content", result.ok)


def test_absolute_include_rejected():
    """绝对路径 include 被拒绝。"""
    result = _compile("""
/ {
#include "/etc/passwd"
};
""", tmp_name="test_pp_absolute")
    _check("absolute include rejected",
           _has_error(result, ErrorCode.INCLUDE_ERROR))


def test_path_traversal_rejected():
    """路径穿越 include 被拒绝。"""
    result = _compile("""
/ {
#include "../outside.htsi"
};
""", tmp_name="test_pp_traversal")
    _check("path traversal rejected",
           _has_error(result, ErrorCode.INCLUDE_ERROR))


# ============================================================
# 运行器
# ============================================================

def main() -> None:
    global _passed, _failed
    _passed = 0
    _failed = 0

    tests = [
        test_basic_input_no_directives,
        test_hash_include_root_level,
        test_include_inline_inside_block,
        test_include_file_not_found,
        test_circular_include,
        test_define_and_macro_expansion,
        test_undef_macro,
        test_ifdef_takes_true_branch,
        test_ifdef_takes_false_branch,
        test_ifndef,
        test_define_with_endif_conditional,
        test_nested_include,
        test_comment_skip,
        test_empty_include_file,
        test_multi_file_include_order,
        test_if_elif_else_endif,
        test_preprocessor_preserves_content,
        test_absolute_include_rejected,
        test_path_traversal_rejected,
    ]

    print("=" * 60)
    print("HTC Preprocessor Tests")
    print("=" * 60)
    for test in tests:
        try:
            test()
        except Exception as e:
            _failed += 1
            import traceback
            print(f"[FAIL] {test.__name__}: unexpected exception: {e}")
            traceback.print_exc()

    print("=" * 60)
    print(f"Results: {_passed} passed, {_failed} failed")
    print("=" * 60)
    sys.exit(1 if _failed > 0 else 0)


if __name__ == "__main__":
    main()
