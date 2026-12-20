#!/bin/bash
# ASan + UBSan smoke test — 编译所有 FAST_TESTS，用 sanitizer 跑一遍
set -e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$SCRIPT_DIR/.."

CXX=${1:-clang++-20}
echo "=== ASan/UBSan smoke with $CXX ==="

source .github/test-list.sh

FLAGS="-std=c++17 -O1 -g -Iinclude -Itests -Itests/common -fsanitize=address,undefined -fno-omit-frame-pointer -fsanitize-recover=address"

ERROR_COUNT=0
PASS_COUNT=0

for src in "${FAST_TESTS[@]}"; do
    bn=$(basename "$src")
    echo -n "  $src ... "
    if $CXX $FLAGS "tests/${src}.cpp" -o "/tmp/asan_${bn}" 2>/tmp/asan_build_${bn}.err; then
        stderr=$(/tmp/asan_${bn} 2>&1) || true
        if echo "$stderr" | grep -qiE "runtime error|heap-buffer-overflow|stack-buffer-overflow|use-after-free|stack-use-after-return|double-free|leaked|ERROR:|AddressSanitizer"; then
            echo "FAIL (sanitizer error)"
            echo "$stderr" | head -8
            ERROR_COUNT=$((ERROR_COUNT + 1))
        else
            echo "PASS"
            PASS_COUNT=$((PASS_COUNT + 1))
        fi
    else
        echo "FAIL (build)"
        tail -3 /tmp/asan_build_${bn}.err
        ERROR_COUNT=$((ERROR_COUNT + 1))
    fi
done

echo ""
echo "=== ASan/UBSan smoke: PASS=$PASS_COUNT FAIL=$ERROR_COUNT ==="
exit $((ERROR_COUNT != 0))
