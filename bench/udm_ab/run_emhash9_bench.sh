#!/bin/bash
# emhash9 home_of A/B 基准测试
# 复用 UDM 官方 maps.h 工作负载（churn: 随机受害者 + pre-generated pool + swap）
#
#  用法: ./run_emhash9_bench.sh [compiler] [rounds] [--contig]
#  compiler:  g++-16 | clang++-20 (默认 g++-16)
#  rounds:    每点重复次数 (默认 7)
#  --contig:  用连续整数键 (home_of 改进的目标场景)，默认 UDM 官方 RNG 随机键
set -euo pipefail

CXX="g++-16"
ROUNDS=7
CONTIG_FLAG=""

# 解析参数
while [[ $# -gt 0 ]]; do
    case "$1" in
        --contig) CONTIG_FLAG="--contig"; shift ;;
        g++-16|g++-14|g++|clang++-20|clang++-18|clang++-17|clang++|x86_64-linux-gnu-g++)
            CXX="$1"; shift ;;
        [0-9]*) ROUNDS="$1"; shift ;;
        *) shift ;;
    esac
done

CXXFLAGS="-O3 -DNDEBUG -std=c++17 -Wall -Wextra"
EMHASH_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BENCH_DIR="$EMHASH_ROOT/bench/udm_ab"
BUILD_DIR="$EMHASH_ROOT/build_emhash9_ab"
TAG_SUFFIX=""
[ -n "$CONTIG_FLAG" ] && TAG_SUFFIX=" (连续整数键)"
CXX_SHORT=${CXX%++*}

echo "=== emhash9 home_of A/B${TAG_SUFFIX} ==="
echo "编译器: $CXX  每点 $ROUNDS 轮交替  ROOT: $EMHASH_ROOT"

# --- 1. 准备 HEAD 基线版 hash_table9.hpp ---
rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR/base/include/emhash"
git -C "$EMHASH_ROOT" show HEAD:include/emhash/hash_table9.hpp > "$BUILD_DIR/base/include/emhash/hash_table9.hpp"
cp "$EMHASH_ROOT/include/emhash/config.hpp" "$BUILD_DIR/base/include/emhash/config.hpp"

# --- 2. 编译 ---
echo "[编译] BASE (HEAD home_of) + XOR (home-of xor) ..."
$CXX $CXXFLAGS -I"$BUILD_DIR/base/include" -I"$EMHASH_ROOT/include" -I"$BENCH_DIR" \
    "$BENCH_DIR/emhash9_bench.cpp" -o "$BUILD_DIR/bench_base"
$CXX $CXXFLAGS -I"$EMHASH_ROOT/include" -I"$BENCH_DIR" \
    "$BENCH_DIR/emhash9_bench.cpp" -o "$BUILD_DIR/bench_xor"
echo "        OK"

# --- 3. 配对交替运行 ---
run_pair() {
    local workload="$1"
    local n="$2"

    # warmup
    "$BUILD_DIR/bench_base" $CONTIG_FLAG W "$workload" "$n" 1 > /dev/null 2>&1
    "$BUILD_DIR/bench_xor"  $CONTIG_FLAG W "$workload" "$n" 1 > /dev/null 2>&1

    local base_ns_list=$(mktemp)
    local xor_ns_list=$(mktemp)

    for i in $(seq 1 "$ROUNDS"); do
        "$BUILD_DIR/bench_base" $CONTIG_FLAG BASE "$workload" "$n" 1 \
            | grep -oP 'median=\K[0-9.]+' >> "$base_ns_list"
        "$BUILD_DIR/bench_xor"  $CONTIG_FLAG XOR  "$workload" "$n" 1 \
            | grep -oP 'median=\K[0-9.]+' >> "$xor_ns_list"
    done

    local base_med=$(sort -n "$base_ns_list" | awk -v k="$ROUNDS" 'BEGIN{mid=(k+1)/2} NR==mid{print}')
    local xor_med=$(sort -n "$xor_ns_list"  | awk -v k="$ROUNDS" 'BEGIN{mid=(k+1)/2} NR==mid{print}')

    local ratio=$(awk -v b="$base_med" -v x="$xor_med" 'BEGIN{printf "%.4f", x/b}')
    local pct=$(awk -v b="$base_med" -v x="$xor_med" 'BEGIN{printf "%+.1f%%", (x-b)/b*100}')

    printf "  %-8s n=%-8zu  base=%-8.2f  xor=%-8.2f  ratio=%-7s  %s\n" \
        "$workload" "$n" "$base_med" "$xor_med" "$ratio" "$pct"

    rm -f "$base_ns_list" "$xor_ns_list"
}

echo ""
echo "=== churn (UDM 官方负载: 随机受害者 + pre-generated pool + swap) ==="
for n in 1000 32000 500000; do
    run_pair "churn" "$n"
done

echo ""
echo "=== build / hit / miss / half / bump ==="
for workload in build hit miss half bump; do
    echo "--- $workload ---"
    for n in 1000 32000 500000; do
        run_pair "$workload" "$n"
    done
done

echo ""
echo "完成。产物保留在 $BUILD_DIR"
