#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
HTC 解析器测试套件

测试词法分析和语法分析: 节点、属性、数组、标签、overlay、删除指令、错误恢复等。

用法: python3 test_parser.py
"""

import sys
import os

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))))

from mkrtos_tool.htc.compiler import HTCCompiler, CompileOptions
from mkrtos_tool.htc.common import ErrorCode, Level
from mkrtos_tool.htc.frontend import Lexer, Parser
from mkrtos_tool.htc.common import Diagnostics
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


def _compile(src: str, tmp_name: str = "test_parser") -> "CompileResult":
    input_path = Path(f"/tmp/htc_{tmp_name}.hts")
    input_path.parent.mkdir(parents=True, exist_ok=True)
    input_path.write_text(src, encoding="utf-8")
    output_path = Path(f"/tmp/htc_{tmp_name}.h")
    opts = CompileOptions(input_path=input_path, output_path=output_path)
    return HTCCompiler().compile(opts)


def _lex(src: str, file_path: str = "/tmp/htc_test_parser.hts") -> list:
    """单独运行词法分析。"""
    diag = Diagnostics()
    lexer = Lexer(src, file_path, diag)
    return lexer.tokenize()


def _parse(src: str, file_path: str = "/tmp/htc_test_parser.hts") -> tuple:
    """单独运行词法+语法分析。"""
    diag = Diagnostics()
    lexer = Lexer(src, file_path, diag)
    tokens = lexer.tokenize()
    parser = Parser(tokens, diag)
    root = parser.parse()
    return root, diag


def _has_error_code(diags, code: ErrorCode) -> bool:
    for d in diags.diagnostics:
        if d.level == Level.ERROR and d.code == code:
            return True
    return False


# ============================================================
# 测试用例
# ============================================================


def test_basic_root():
    """基本 root 节点 / { }; 解析。"""
    root, diag = _parse("""
/ {
    model = "test";
};
""")
    _check("basic root node", len(root.properties) >= 1)


def test_string_property():
    """字符串属性: prop = "hello"。"""
    root, diag = _parse("""
/ {
    model = "hello";
};
""")
    _check("string property", not diag.has_errors())


def test_number_property():
    """数字属性: prop = <0x1000>。"""
    root, diag = _parse("""
/ {
    reg = <0x1000>;
};
""")
    _check("number property (hex)", not diag.has_errors())


def test_decimal_number_property():
    """十进制数字属性。"""
    root, diag = _parse("""
/ {
    baud = <115200>;
};
""")
    _check("decimal number property", not diag.has_errors())


def test_float_property():
    """浮点数属性。"""
    root, diag = _parse("""
/ {
    voltage = <3.3>;
};
""")
    _check("float property", not diag.has_errors())


def test_bare_property_flag():
    """裸属性 flag: prop; (无值)。"""
    root, diag = _parse("""
/ {
    interrupt-tx;
};
""")
    _check("bare property flag", not diag.has_errors())


def test_reference_value():
    """引用: <&gpioa>。"""
    root, diag = _parse("""
/ {
    pinctrl-0 = <&gpioa>;
};
""")
    _check("reference value &label", not diag.has_errors())


def test_path_reference_value():
    """路径引用: &{/soc/uart0}。"""
    root, diag = _parse("""
/ {
    ref = <&{/soc/device@0x1000}>;
};
""")
    _check("path reference &{/path}", not diag.has_errors())


def test_expanded_array():
    """展开数组: <1 2 3>。"""
    root, diag = _parse("""
/ {
    values = <1 2 3>;
};
""")
    _check("expanded array", not diag.has_errors())


def test_inline_array():
    """内联数组: [1, 2, 3]。"""
    root, diag = _parse("""
/ {
    pins = [1, 2, 3];
};
""")
    # 带有 INLINE 数组属性的文件编译可能有一些 warn，但解析不应有 error
    _check("inline array parsing", not diag.has_errors())


def test_label_on_node():
    """标签: label: node_name { }。"""
    root, diag = _parse("""
/ {
    mylabel: device {
        compatible = "test";
    };
};
""")
    _check("label on node", not diag.has_errors())


def test_address_on_node():
    """地址: node@0x1000 { }。"""
    root, diag = _parse("""
/ {
    device@0x1000 {
        compatible = "test";
    };
};
""")
    _check("address on node", not diag.has_errors())


def test_child_node_nesting():
    """子节点嵌套。"""
    root, diag = _parse("""
/ {
    parent {
        child {
            grandchild {
                prop = <1>;
            };
        };
    };
};
""")
    _check("child node nesting", not diag.has_errors())


def test_basic_overlay_label():
    """overlay 基本: &label { prop; }。"""
    _compile_result = _compile("""
/ {
    dev: device@0x1000 {
        compatible = "test";
        reg = <0x1000>;
    };
    &dev {
        status = "okay";
    };
};
""")
    _check("basic overlay &label", _compile_result.ok)


def test_overlay_nested_child():
    """overlay 嵌套子节点: &label { child { }; }。"""
    result = _compile("""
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
    _check("overlay nested child", result.ok)


def test_overlay_label_append():
    """overlay 标签追加: new_label: &label { }。"""
    result = _compile("""
/ {
    dev: device@0x1000 {
        compatible = "test,dev";
    };
    alias: &dev {
    };
};
""")
    _check("overlay label append", result.ok)


def test_delete_node():
    """/delete-node/ name; 指令。"""
    root, diag = _parse("""
/ {
    parent {
        child@0x100 {
            compatible = "test";
        };
    };
    &parent {
        /delete-node/ child@0x100;
    };
};
""")
    _check("delete-node directive", not diag.has_errors())


def test_delete_property():
    """/delete-property/ name; 指令。"""
    root, diag = _parse("""
/ {
    dev: device@0x1000 {
        removable = <1>;
    };
    &dev {
        /delete-property/ removable;
    };
};
""")
    _check("delete-property directive", not diag.has_errors())


def test_missing_lbrace_error_recovery():
    """错误恢复: 缺少 {。"""
    root, diag = _parse("""
/ {
    broken_node
        prop = <1>;
    };
};
""")
    _check("missing lbrace error recovery",
           diag.has_errors(),
           "should report errors for missing {" if not diag.has_errors() else "")


def test_missing_rbrace_error_recovery():
    """错误恢复: 缺少 }。"""
    root, diag = _parse("""
/ {
    device {
        compatible = "test";
};
""")
    _check("missing rbrace error recovery", diag.has_errors())


def test_invalid_token():
    """非法字符 token 错误。"""
    root, diag = _parse("""
/ {
    device {
        compatible = "test";
        bad = $invalid;
    };
};
""")
    _check("invalid token error", diag.has_errors())


def test_line_comment():
    """// 注释被正确跳过。"""
    root, diag = _parse("""
// This is a comment
/ {
    // Another comment
    model = "test"; // inline comment
};
""")
    _check("line comment skip", not diag.has_errors())


def test_empty_file():
    """空文件解析。"""
    root, diag = _parse("")
    # 空文件应该生成一个只有 EOF 的 token 流，parse 可能报错
    # 本测试验证不崩溃
    _check("empty file no crash", root is not None)


def test_empty_root():
    """空 root 节点 / { };。"""
    root, diag = _parse("""
/ {
};
""")
    _check("empty root", not diag.has_errors())


def test_multiple_properties():
    """多属性节点。"""
    root, diag = _parse("""
/ {
    device@0x1000 {
        compatible = "test,device";
        reg = <0x1000 0x100>;
        irq = <37>;
        status = "okay";
        interrupt-tx;
    };
};
""")
    _check("multiple properties", not diag.has_errors())


# ============================================================
# 运行器
# ============================================================

def main() -> None:
    global _passed, _failed
    _passed = 0
    _failed = 0

    tests = [
        test_basic_root,
        test_string_property,
        test_number_property,
        test_decimal_number_property,
        test_float_property,
        test_bare_property_flag,
        test_reference_value,
        test_path_reference_value,
        test_expanded_array,
        test_inline_array,
        test_label_on_node,
        test_address_on_node,
        test_child_node_nesting,
        test_basic_overlay_label,
        test_overlay_nested_child,
        test_overlay_label_append,
        test_delete_node,
        test_delete_property,
        test_missing_lbrace_error_recovery,
        test_missing_rbrace_error_recovery,
        test_invalid_token,
        test_line_comment,
        test_empty_file,
        test_empty_root,
        test_multiple_properties,
    ]

    print("=" * 60)
    print("HTC Parser Tests")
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
