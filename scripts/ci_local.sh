#!/usr/bin/env bash
# Build and run the fast (unit + memory) CI tests locally.
# Usage: bash scripts/ci_local.sh [compiler]
set +e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$ROOT_DIR/tests" || exit 1
CXX="${1:-g++-16}"

# Use the same test list as CI; paths are relative to tests/.
source "$ROOT_DIR/.github/test-list.sh"

# BOM guard: a UTF-8 BOM sneaks in via IDE saves and breaks g++ builds outright
# ("'...' does not name a type" at the header's line 1). Fail fast with a
# clear message instead of a confusing parse error deep in the build.
bom_files=""
for f in $(find ../include ../tests ../bench -type f \( -name '*.hpp' -o -name '*.cpp' -o -name '*.h' \) 2>/dev/null); do
    if [ "$(head -c 3 "$f" | od -An -tx1 | tr -d ' \n')" = "efbbbf" ]; then
        bom_files="$bom_files $f"
    fi
done
if [ -n "$bom_files" ]; then
    echo "=== FAIL: UTF-8 BOM detected (IDE save? strip before building) ==="
    for f in $bom_files; do echo "  BOM: $f"; done
    exit 1
fi
echo "=== BOM guard: OK ==="

echo "=== Building with $CXX ==="
FLAGS="-std=c++17 -O2 -I../include -I. -Icommon"
failed=0
total=0
built=()
for src in "${FAST_TESTS[@]}"; do
    bn=$(basename "$src" .cpp)
    total=$((total+1))
    if $CXX $FLAGS "$src.cpp" -o "/tmp/${CXX}_${bn}" 2>/tmp/build_err_${CXX}_${bn}.txt; then
        echo "  OK  $bn"
        built+=("$bn")
    else
        echo "  FAIL $bn ($src.cpp)"
        tail -3 /tmp/build_err_${CXX}_${bn}.txt
        failed=$((failed+1))
    fi
done
echo "=== Build: $((total-failed))/$total succeeded, $failed failed ==="

echo ""
echo "=== Running unit + memory tests ==="
runned=0
run_failed=0
for src in "${FAST_TESTS[@]}"; do
    bn=$(basename "$src" .cpp)
    runned=$((runned+1))
    exe="/tmp/${CXX}_${bn}"
    if [ -x "$exe" ]; then
        if timeout 180 "$exe" >/tmp/run_${CXX}_${bn}.log 2>&1; then
            echo "  PASS $bn"
        else
            rc=$?
            echo "  FAIL $bn (exit=$rc)"
            tail -5 /tmp/run_${CXX}_${bn}.log
            run_failed=$((run_failed+1))
        fi
    else
        echo "  SKIP $bn (build failed)"
    fi
done
echo "=== Ran $runned tests, $run_failed failed ==="

# Debug harness: built only in CI's build job with -O0; keep it in the local gate
# because a namespace/API break here compiles nowhere else in the fast list.
echo ""
echo "=== Debug harness ==="
for src in "${DEBUG_TESTS[@]}"; do
    bn=$(basename "$src")
    if $CXX -std=c++17 -g -O0 -I../include -I. -Icommon "debug/${bn}.cpp" -o "/tmp/${CXX}_${bn}" 2>/tmp/build_err_${CXX}_${bn}.txt; then
        echo "  OK  $bn"
        if timeout 300 "/tmp/${CXX}_${bn}" >/tmp/run_${CXX}_${bn}.log 2>&1; then
            echo "  PASS $bn"
        else
            rc=$?
            echo "  FAIL $bn (exit=$rc)"
            tail -5 /tmp/run_${CXX}_${bn}.log
            failed=$((failed+1))
        fi
    else
        echo "  FAIL $bn (debug/${bn}.cpp)"
        tail -3 /tmp/build_err_${CXX}_${bn}.txt
        failed=$((failed+1))
    fi
done
echo "=== Total failures: $failed ==="
exit $((failed != 0 || run_failed != 0))
