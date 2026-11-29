#!/usr/bin/env bash
set +e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$SCRIPT_DIR/../tests" || exit 1
CXX="${1:-g++-16}"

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
# Glob unit/*.cpp so a newly added test is picked up without editing this file
# (tests/CMakeLists.txt registers the same set via file(GLOB)).
for f in unit/*.cpp; do
    bn=$(basename "$f" .cpp)
    total=$((total+1))
    if $CXX $FLAGS "$f" -o "/tmp/${CXX}_${bn}" 2>/tmp/build_err_${CXX}_${bn}.txt; then
        echo "  OK  $bn"
    else
        echo "  FAIL $bn"
        tail -3 /tmp/build_err_${CXX}_${bn}.txt
        failed=$((failed+1))
    fi
done
echo "=== Build: $((total-failed))/$total succeeded, $failed failed ==="

echo ""
echo "=== Running unit tests ==="
runned=0
for f in unit/*.cpp; do
    bn=$(basename "$f" .cpp)
    runned=$((runned+1))
    exe="/tmp/${CXX}_${bn}"
    if [ -x "$exe" ]; then
        if timeout 120 "$exe" >/tmp/run_${CXX}_${bn}.log 2>&1; then
            echo "  PASS $bn"
        else
            echo "  FAIL $bn (exit=$?)"
            tail -5 /tmp/run_${CXX}_${bn}.log
        fi
    fi
done
echo "=== Ran $runned tests ==="
