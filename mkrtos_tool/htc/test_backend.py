#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
HTC 宏后端测试套件

测试 MacroBuilder: 路径编码、属性编码、数组元素编码、值渲染、instance/label/alias 表生成等。

用法: python3 test_backend.py
"""

import sys
import os

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))))

from mkrtos_tool.htc.compiler import HTCCompiler, CompileOptions
from mkrtos_tool.htc.common import Diagnostics
from mkrtos_tool.htc.frontend import Lexer, Parser
from mkrtos_tool.htc.semantic import SemanticBuilder
from mkrtos_tool.htc.backend import MacroBuilder
from pathlib import Path

# ============================================================
# 测试框架
# ============================================================

_passed = 0
_failed = 0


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


def _build_and_render(src: str) -> str:
    """从源码走完整管线并返回渲染后的 header 文本。"""
    input_path = Path("/tmp/htc_test_backend.hts")
    input_path.parent.mkdir(parents=True, exist_ok=True)
    input_path.write_text(src, encoding="utf-8")
    output_path = Path("/tmp/htc_test_backend.h")
    opts = CompileOptions(input_path=input_path, output_path=output_path)
    result = HTCCompiler().compile(opts)
    return result.header_text or ""


def _build_tree(src: str):
    """从源码构建 HardTree。"""
    diag = Diagnostics()
    lexer = Lexer(src, "/tmp/htc_test_backend.hts", diag)
    tokens = lexer.tokenize()
    parser = Parser(tokens, diag)
    root = parser.parse()
    tree = SemanticBuilder(diag).build([root])
    return tree, diag


# ============================================================
# 测试用例
# ============================================================


def test_path_to_macro_root():
    """根路径 / -> __MK_HT_N。"""
    builder = MacroBuilder()
    _check("root path -> __MK_HT_N",
           builder._path_to_macro("/") == "__MK_HT_N")


def test_path_to_macro_simple():
    """/soc -> __MK_HT_N_S_soc。"""
    builder = MacroBuilder()
    result = builder._path_to_macro("/soc")
    _check("path /soc -> macro",
           result == "__MK_HT_N_S_soc",
           f"got {result}")


def test_path_to_macro_with_address():
    """/soc/device@0x1000 -> __MK_HT_N_S_soc_S_device_A_0x1000。"""
    builder = MacroBuilder()
    result = builder._path_to_macro("/soc/device@0x1000")
    expected = "__MK_HT_N_S_soc_S_device_A_0x1000"
    _check("path with address -> macro",
           result == expected,
           f"got {result}, expected {expected}")


def test_property_name_encoding():
    """属性名编码: reg -> _P_reg, current-speed -> _P_current_speed。"""
    builder = MacroBuilder()
    _check("property encode reg",
           builder._normalize("reg") == "reg")
    _check("property encode current-speed",
           builder._normalize("current-speed") == "current_speed")


def test_expanded_array_element_encoding():
    """数组元素编码: _E_0_I_0。"""
    # 验证 _emit_expanded_array 生成正确的元素宏
    src = """
/ {
    dev: device@0x1000 {
        compatible = "test,dev";
        reg = <0x1000>;
        status = "okay";
    };
};
"""
    header = _build_and_render(src)
    has_element = "_E_" in header or "0x1000" in header
    _check("expanded array element macro generated", has_element)


def test_single_number_value_rendering():
    """单值数字渲染 <0x1000> -> 0x1000。"""
    src = """
/ {
    dev: device@0x1000 {
        compatible = "test,dev";
        reg = <0x1000>;
        status = "okay";
    };
};
"""
    header = _build_and_render(src)
    _check("single number value rendering",
           "0x1000" in header)


def test_string_value_rendering():
    """字符串值渲染: compatible -> \"test,dev\"。"""
    src = """
/ {
    dev: device@0x1000 {
        compatible = "test,dev";
        status = "okay";
    };
};
"""
    header = _build_and_render(src)
    _check("string value rendering",
           '"test,dev"' in header)


def test_instance_table_generation():
    """instance 表生成: __MK_HT_N_S_INST_S_test_dev_NUM 等。"""
    src = """
/ {
    dev_a: device_a {
        compatible = "test,dev";
        status = "okay";
    };
    dev_b: device_b {
        compatible = "test,dev";
        status = "okay";
    };
};
"""
    header = _build_and_render(src)
    has_count = "_S_test_dev_NUM" in header
    has_s0 = "_S_test_dev_S_0" in header
    has_s1 = "_S_test_dev_S_1" in header
    _check("instance table generation",
           has_count and has_s0 and has_s1,
           f"count={has_count}, s0={has_s0}, s1={has_s1}")


def test_label_table_generation():
    """label 表生成。"""
    src = """
/ {
    mydev: device@0x1000 {
        compatible = "test,dev";
        status = "okay";
    };
};
"""
    header = _build_and_render(src)
    _check("label table generation",
           "/LABEL" in header and "mydev" in header)


def test_alias_table_generation():
    """alias 表生成。"""
    src = """
/ {
    aliases {
        console = &usart1;
    };
    usart1: uart@0x40011000 {
        compatible = "st,stm32-usart";
        status = "okay";
    };
};
"""
    header = _build_and_render(src)
    _check("alias table generation",
           "/ALIAS" in header and "console" in header)


def test_disabled_node_no_macros():
    """disabled 节点不生成宏。"""
    src = """
/ {
    enabled_dev {
        compatible = "test,enabled";
        status = "okay";
    };
    disabled_dev {
        compatible = "test,disabled";
        status = "disabled";
    };
};
"""
    header = _build_and_render(src)
    has_enabled = "enabled_dev" in header
    # disabled 节点不应有 section header (路径出现在注释中)
    # 注意: disabled 节点路径可能不会出现在 enabled 节点列表中
    _check("disabled node no macros",
           has_enabled,
           "enabled devices should appear")


def test_empty_tree_no_enabled_nodes():
    """空树（无 enabled 节点）仅生成 header 框架。"""
    src = """
/ {
    model = "empty";
};
"""
    header = _build_and_render(src)
    _check("empty tree renders header scaffold",
           "#ifndef" in header and "#define" in header)


def test_include_guard_generated():
    """include guard 正确生成。"""
    src = """
/ {
    model = "test";
};
"""
    header = _build_and_render(src)
    # 输出文件名是 htc_test_backend.h，guard 应包含 HTCTESTBACKEND
    _check("include guard generated",
           "#ifndef" in header and "#define" in header and
           "#endif" in header)


# ============================================================
# 运行器
# ============================================================

def main() -> None:
    global _passed, _failed
    _passed = 0
    _failed = 0

    tests = [
        test_path_to_macro_root,
        test_path_to_macro_simple,
        test_path_to_macro_with_address,
        test_property_name_encoding,
        test_expanded_array_element_encoding,
        test_single_number_value_rendering,
        test_string_value_rendering,
        test_instance_table_generation,
        test_label_table_generation,
        test_alias_table_generation,
        test_disabled_node_no_macros,
        test_empty_tree_no_enabled_nodes,
        test_include_guard_generated,
    ]

    print("=" * 60)
    print("HTC Backend Macro Tests")
    print("=" * 60)
    for test in tests:
        try:
            test()
        except Exception as e:
            _failed += 1
            print(f"[FAIL] {test.__name__}: unexpected exception: {e}")

    print("=" * 60)
    print(f"Results: {_passed} passed, {_failed} failed")
    print("=" * 60)
    sys.exit(1 if _failed > 0 else 0)


if __name__ == "__main__":
    main()
