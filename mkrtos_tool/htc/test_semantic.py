#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
HTC 语义构建器测试套件

测试 SemanticBuilder 和 HardTree/HardNode: 路径生成、status 处理、compatible 提取、
label 注册、overlay 合并、delete 指令、alias 等。

用法: python3 test_semantic.py
"""

import sys
import os

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))))

from mkrtos_tool.htc.compiler import HTCCompiler, CompileOptions
from mkrtos_tool.htc.common import Diagnostics
from mkrtos_tool.htc.frontend import Lexer, Parser
from mkrtos_tool.htc.semantic import SemanticBuilder
from mkrtos_tool.htc.validation import TreeValidator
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


def _build_tree_full(src: str) -> tuple:
    """完整编译管线: semantic + validation（含 alias 解析）。"""
    diag = Diagnostics()
    lexer = Lexer(src, "/tmp/htc_test_semantic_full.hts", diag)
    tokens = lexer.tokenize()
    parser = Parser(tokens, diag)
    root = parser.parse()
    tree = SemanticBuilder(diag).build([root])
    TreeValidator(diag).validate(tree)
    return tree, diag


def _build_tree_direct(src: str) -> tuple:
    """仅 SemanticBuilder（不含 TreeValidator），用于测试构建阶段。"""
    diag = Diagnostics()
    lexer = Lexer(src, "/tmp/htc_test_semantic_direct.hts", diag)
    tokens = lexer.tokenize()
    parser = Parser(tokens, diag)
    root = parser.parse()
    tree = SemanticBuilder(diag).build([root])
    return tree, diag


# ============================================================
# 测试用例
# ============================================================


def test_canonical_path_generation():
    """规范路径生成: soc/device@0x1000 -> /soc/device@0x1000。"""
    tree, diag = _build_tree_direct("""
/ {
    soc {
        device@0x1000 {
            compatible = "test,dev";
        };
    };
};
""")
    path = "/soc/device@0x1000"
    _check("canonical path generation",
           path in tree.nodes_by_path,
           f"expected {path} in {list(tree.nodes_by_path.keys())}")


def test_status_okay():
    """status = \"okay\" -> effective_status = \"okay\"。"""
    tree, diag = _build_tree_direct("""
/ {
    device {
        status = "okay";
    };
};
""")
    node = tree.nodes_by_path.get("/device")
    _check("status okay -> effective okay",
           node is not None and node.effective_status == "okay")


def test_status_disabled_node_not_in_enabled():
    """status = \"disabled\" -> effective_status = \"disabled\"。"""
    tree, diag = _build_tree_direct("""
/ {
    disabled_dev {
        status = "disabled";
    };
    okay_dev {
        status = "okay";
    };
};
""")
    disabled = tree.nodes_by_path["/disabled_dev"]
    okay = tree.nodes_by_path["/okay_dev"]
    _check("disabled effective status",
           disabled.effective_status == "disabled" and
           okay.effective_status == "okay")


def test_status_inheritance_child_of_disabled():
    """父节点 disabled -> 子节点也 disabled。"""
    tree, diag = _build_tree_direct("""
/ {
    parent {
        status = "disabled";
        child {
            status = "okay";
        };
    };
};
""")
    child = tree.nodes_by_path.get("/parent/child")
    _check("status inheritance from disabled parent",
           child is not None and child.effective_status == "disabled")


def test_status_priority():
    """status = \"prio(5)\" 正确处理优先级。"""
    tree, diag = _build_tree_direct("""
/ {
    dev {
        status = "prio(3)";
    };
};
""")
    node = tree.nodes_by_path.get("/dev")
    _check("priority status prio(3)",
           node is not None and node.effective_status == "prio(3)")


def test_compatible_single_string():
    """compatible 单字符串提取。"""
    tree, diag = _build_tree_direct("""
/ {
    dev {
        compatible = "st,stm32-uart";
    };
};
""")
    node = tree.nodes_by_path["/dev"]
    _check("compatible single string",
           node.compatible == ["st,stm32-uart"])


def test_compatible_array():
    """compatible 数组提取。"""
    tree, diag = _build_tree_direct("""
/ {
    dev {
        compatible = "vendor,device", "generic,fallback";
    };
};
""")
    node = tree.nodes_by_path["/dev"]
    _check("compatible array",
           node.compatible == ["vendor,device", "generic,fallback"])


def test_label_registration_and_lookup():
    """label 注册和查找。"""
    tree, diag = _build_tree_direct("""
/ {
    mydev: device@0x1000 {
        compatible = "test";
    };
};
""")
    _check("label registration",
           tree.labels.get("mydev") == "/device@0x1000")


def test_label_map_multi_node():
    """label_map 跨节点正确性。"""
    tree, diag = _build_tree_direct("""
/ {
    dev_a: device_a {
        compatible = "test,a";
    };
    dev_b: device_b {
        compatible = "test,b";
    };
};
""")
    _check("label map multi-node",
           tree.labels.get("dev_a") == "/device_a" and
           tree.labels.get("dev_b") == "/device_b")


def test_overlay_property_override():
    """overlay 属性覆盖: 同名属性被覆盖。"""
    tree, diag = _build_tree_direct("""
/ {
    dev: device@0x1000 {
        compatible = "test,dev";
        ngpios = <16>;
    };
    &dev {
        ngpios = <64>;
    };
};
""")
    node = tree.nodes_by_path["/device@0x1000"]
    ngpios_props = [p for p in node.properties if p.name == "ngpios"]
    _check("overlay property override (count)",
           len(ngpios_props) == 1,
           f"expected 1, got {len(ngpios_props)}")


def test_overlay_append_new_property():
    """overlay 追加新属性。"""
    tree, diag = _build_tree_direct("""
/ {
    dev: device@0x1000 {
        compatible = "test,dev";
    };
    &dev {
        current-speed = <115200>;
    };
};
""")
    node = tree.nodes_by_path["/device@0x1000"]
    cs_props = [p for p in node.properties if p.name == "current-speed"]
    _check("overlay append new property",
           len(cs_props) == 1)


def test_overlay_status_linkage():
    """overlay status 联动: &label { status = \"okay\"; } 更新 effective_status。"""
    tree, diag = _build_tree_direct("""
/ {
    dev: device@0x1000 {
        compatible = "test";
        status = "disabled";
    };
    &dev {
        status = "okay";
    };
};
""")
    node = tree.nodes_by_path["/device@0x1000"]
    _check("overlay status linkage",
           node.effective_status == "okay",
           f"expected okay, got {node.effective_status}")


def test_overlay_child_merge():
    """overlay 子节点合并: 新子节点添加到目标节点。"""
    tree, diag = _build_tree_direct("""
/ {
    bus: spi@0x2000 {
        compatible = "test,spi";
    };
    &bus {
        flash@0 {
            compatible = "test,flash";
        };
    };
};
""")
    flash = tree.nodes_by_path.get("/spi@0x2000/flash@0")
    _check("overlay child merge",
           flash is not None and flash.compatible == ["test,flash"])


def test_overlay_target_not_found():
    """overlay 目标不存在时的错误。"""
    tree, diag = _build_tree_direct("""
/ {
    dev: device@0x1000 {
        compatible = "test";
    };
    &nonexistent {
        status = "okay";
    };
};
""")
    _check("overlay target not found error",
           diag.has_errors(),
           "should report UNDEFINED_OVERLAY_TARGET" if not diag.has_errors() else "")


def test_delete_node_removes_child():
    """/delete-node/ 删除子节点（overlay 需要 target 有 label）。"""
    tree, diag = _build_tree_direct("""
/ {
    p: parent {
        compatible = "test";
        child {
            compatible = "test,child";
        };
    };
    &p {
        /delete-node/ child;
    };
};
""")
    parent = tree.nodes_by_path["/parent"]
    _check("delete-node removes child",
           "/parent/child" not in parent.children)


def test_delete_property_removes_prop():
    """/delete-property/ 删除属性。"""
    tree, diag = _build_tree_direct("""
/ {
    dev: device@0x1000 {
        removable = <1>;
        keep = <2>;
    };
    &dev {
        /delete-property/ removable;
    };
};
""")
    node = tree.nodes_by_path["/device@0x1000"]
    removable = [p for p in node.properties if p.name == "removable"]
    keep = [p for p in node.properties if p.name == "keep"]
    _check("delete-property removes prop",
           len(removable) == 0 and len(keep) == 1)


def test_alias_node_registration():
    """alias 节点注册到 aliases 表（需 TreeValidator 解析）。"""
    tree, diag = _build_tree_full("""
/ {
    aliases {
        console = &usart1;
    };
    usart1: uart@0x40011000 {
        compatible = "st,stm32-usart";
    };
};
""")
    _check("alias node registration",
           tree.aliases.get("console") == "/uart@0x40011000",
           f"aliases: {tree.aliases}")


# ============================================================
# 运行器
# ============================================================

def main() -> None:
    global _passed, _failed
    _passed = 0
    _failed = 0

    tests = [
        test_canonical_path_generation,
        test_status_okay,
        test_status_disabled_node_not_in_enabled,
        test_status_inheritance_child_of_disabled,
        test_status_priority,
        test_compatible_single_string,
        test_compatible_array,
        test_label_registration_and_lookup,
        test_label_map_multi_node,
        test_overlay_property_override,
        test_overlay_append_new_property,
        test_overlay_status_linkage,
        test_overlay_child_merge,
        test_overlay_target_not_found,
        test_delete_node_removes_child,
        test_delete_property_removes_prop,
        test_alias_node_registration,
    ]

    print("=" * 60)
    print("HTC Semantic Builder Tests")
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
