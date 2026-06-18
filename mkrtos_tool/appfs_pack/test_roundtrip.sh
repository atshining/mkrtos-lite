#!/bin/bash
#
# test_roundtrip.sh — AppFS 打包工具回归测试
#
# 测试策略：打包 → 解包 → 逐文件二进制对比
# 覆盖：基础功能、边界条件、错误处理
#
# 使用方式:
#   cd mkrtos_tool/appfs_pack/build && cmake .. && make && ctest
#   或直接: ./test_roundtrip.sh [path/to/appfs_pack]

set -e

# ================================================================
# 配置
# ================================================================

TOOL="${1:-./build/appfs_pack}"
TEST_ROOT=$(mktemp -d -t appfs_test.XXXXXX)
PASS=0
FAIL=0
TOTAL=0

cleanup() {
    rm -rf "$TEST_ROOT"
}
trap cleanup EXIT

# ================================================================
# 辅助函数
# ================================================================

make_test_dir() {
    local name="$1"; shift
    local dir="$TEST_ROOT/$name"
    mkdir -p "$dir"
    # 通过函数参数创建文件：make_test_dir foo "hello.txt:Hello World" "data.bin:16:urandom"
    for spec in "$@"; do
        local fname="${spec%%:*}"
        local rest="${spec#*:}"
        local fsize="${rest%%:*}"
        local ftype="${rest#*:}"
        local fpath="$dir/$fname"

        case "$ftype" in
            urandom)
                dd if=/dev/urandom of="$fpath" bs="$fsize" count=1 2>/dev/null
                ;;
            zero)
                dd if=/dev/zero of="$fpath" bs="$fsize" count=1 2>/dev/null
                ;;
            *)
                # 直接内容
                echo -n "$rest" > "$fpath"
                ;;
        esac
    done
    echo "$dir"
}

run_test() {
    local desc="$1"; shift
    TOTAL=$((TOTAL + 1))
    echo ""
    echo "--- TEST $TOTAL: $desc ---"
    if "$@"; then
        echo "  => PASS"
        PASS=$((PASS + 1))
    else
        echo "  => FAIL"
        FAIL=$((FAIL + 1))
    fi
}

# ================================================================
# 基础 round-trip 验证函数
# ================================================================

do_roundtrip() {
    local test_name="$1"
    local src_dir="$2"
    local block_size="$3"
    local extra_flags="${4:-}"

    local img="$TEST_ROOT/${test_name}.img"
    local out_dir="$TEST_ROOT/${test_name}_out"

    mkdir -p "$out_dir"

    # 1. 打包
    if ! $TOOL -i "$src_dir" -o "$img" -b "$block_size" $extra_flags -f > /dev/null; then
        echo "    PACK FAILED"
        return 1
    fi

    # 2. 解包
    if ! $TOOL -x "$img" -o "$out_dir" -f > /dev/null; then
        echo "    UNPACK FAILED"
        return 1
    fi

    # 3. 逐文件对比（用 find 避免空目录 glob 展开为 *）
    local mismatch=0
    local src_count=0
    local out_count=0
    while IFS= read -r f; do
        src_count=$((src_count + 1))
        local name
        name=$(basename "$f")
        if [ -f "$out_dir/$name" ]; then
            out_count=$((out_count + 1))
            if ! cmp -s "$f" "$out_dir/$name"; then
                echo "    MISMATCH: $name"
                mismatch=1
            fi
        else
            echo "    MISSING: $name (not in output)"
            mismatch=1
        fi
    done < <(find "$src_dir" -maxdepth 1 -type f | sort)

    # 4. 检查数量一致
    local out_total
    out_total=$(find "$out_dir" -maxdepth 1 -type f | wc -l)
    if [ "$src_count" -ne "$out_total" ]; then
        echo "    COUNT MISMATCH: src=$src_count out=$out_total"
        mismatch=1
    fi

    return $mismatch
}

# ================================================================
# 测试用例
# ================================================================

# ---- Group 1: 基础 round-trip ----

run_test "基本文件（文本+二进制+空文件+单字节）" do_roundtrip basic \
    "$(make_test_dir basic \
        "hello.txt:Hello, AppFS!" \
        "data.bin:16:urandom" \
        "empty.bin:" \
        "one.txt:X" \
        "short.txt:short" \
    )" 128

run_test "不同块大小 (256)" do_roundtrip block256 \
    "$(make_test_dir block256 \
        "hello.txt:Hello World" \
        "rnd.bin:511:urandom" \
    )" 256

run_test "不同块大小 (4096)" do_roundtrip block4096 \
    "$(make_test_dir block4096 \
        "app.bin:100:urandom" \
    )" 4096

# ---- Group 2: 边界条件 ----

run_test "空目录" do_roundtrip empty \
    "$(make_test_dir empty)" 128

run_test "最多文件名长度 (51 字符)" do_roundtrip longname \
    "$(make_test_dir longname \
        "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx:maxname" \
    )" 128

run_test "精确块对齐文件 (256=2*128)" do_roundtrip aligned \
    "$(make_test_dir aligned \
        "exact.bin:256:urandom" \
    )" 128

run_test "跨块文件 (300 字节, 块 128)" do_roundtrip crossblock \
    "$(make_test_dir crossblock \
        "cross.bin:300:urandom" \
    )" 128

run_test "全零二进制文件" do_roundtrip zerofile \
    "$(make_test_dir zerofile \
        "zeros.bin:256:zero" \
    )" 128

run_test "大量小文件 (30 个)" do_roundtrip manyfiles \
    "$(make_test_dir manyfiles \
        $(for i in $(seq -w 1 30); do echo "s${i}.txt:data_$i"; done) \
    )" 128

# ---- Group 3: 手动指定 block_nr ----

run_test "手动指定 block_nr (充足空间)" do_roundtrip manual_n \
    "$(make_test_dir manual_n \
        "test.txt:hello" \
    )" 128 "-n 20"

# ---- Group 4: 错误处理 ----

run_test "覆盖保护（无 -f 时文件已存在）" \
    bash -c "
        d='$TEST_ROOT/err_exist'
        mkdir -p \"\$d\"
        echo X > \"\$d/x.txt\"
        img='$TEST_ROOT/err_exist.img'
        '$TOOL' -i \"\$d\" -o \"\$img\" -b 128 -f > /dev/null
        '$TOOL' -i \"\$d\" -o \"\$img\" -b 128 2>&1 | grep -q 'already exists'
    "

run_test "block_nr 过小" \
    bash -c "
        d='$TEST_ROOT/err_small'
        mkdir -p \"\$d\"
        echo HelloWorld > \"\$d/x.txt\"
        '$TOOL' -i \"\$d\" -o '$TEST_ROOT/err_small.img' -b 128 -n 1 -f 2>&1 | grep -q 'too small'
    "

run_test "缺少 -i/-x 参数" \
    bash -c "'$TOOL' -o /tmp/nonexist.img 2>&1 | grep -q 'specify'"

run_test "无效魔数检测" \
    bash -c "
        # 构造一个足够大的文件（至少 44 字节 = sizeof(fs_info_save_t)）
        dd if=/dev/zero of='$TEST_ROOT/bad_magic.img' bs=128 count=1 2>/dev/null
        printf 'NOTAPPFS' | dd of='$TEST_ROOT/bad_magic.img' bs=1 seek=0 conv=notrunc 2>/dev/null
        '$TOOL' -x '$TEST_ROOT/bad_magic.img' -o '$TEST_ROOT/bad_out' -f 2>&1 | grep -q 'invalid magic'
    "

run_test "检查非法文件（目录跳过）" \
    bash -c "
        d='$TEST_ROOT/skip_dir'
        mkdir -p \"\$d/subdir\" \"\$d/valid\"
        echo data > \"\$d/valid/data.txt\"
        '$TOOL' -i \"\$d\" -o '$TEST_ROOT/skip_dir.img' -b 128 -f 2>&1 | grep -q 'not a regular file'
    "

run_test "检查文件名过长跳过" \
    bash -c "
        d='$TEST_ROOT/longname_skip'
        mkdir -p \"\$d\"
        longname=\$(python3 -c 'print(\"x\"*52)')
        echo data > \"\$d/\$longname\"
        echo ok > \"\$d/good.txt\"
        '$TOOL' -i \"\$d\" -o '$TEST_ROOT/longname_skip.img' -b 128 -f 2>&1 | grep -q 'too long'
    "

# ---- Group 5: 帮助信息 ----

run_test "帮助信息 (-h)" \
    bash -c "'$TOOL' -h 2>&1 | grep -q 'AppFS format version'"

# ================================================================
# 结果汇总
# ================================================================

echo ""
echo "============================================"
echo "  Test Results: $PASS/$TOTAL passed"
if [ "$FAIL" -gt 0 ]; then
    echo "                 $FAIL FAILED"
fi
echo "============================================"

exit $FAIL
