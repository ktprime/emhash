#!/usr/bin/env bash
# Quick CI: rerun a small core set using binaries produced by ci_local.sh.
# Usage: bash scripts/ci_quick.sh [compiler]
#
# This intentionally does not compile anything. Missing binaries are failures,
# so run `bash scripts/ci_local.sh <compiler>` first.
set +e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
CXX="${1:-g++-16}"

CORE_TESTS=(
    test_crud
    test_full_api
    test_edge_cases
    test_string_keys
    test_emilib_lifecycle
    test_ht8_optimizations
)

fail=0
for t in "${CORE_TESTS[@]}"; do
    exe="/tmp/${CXX}_$t"
    if [ -x "$exe" ]; then
        if timeout 60 "$exe" >/dev/null 2>&1; then
            echo "PASS $t"
        else
            echo "FAIL $t"
            fail=1
        fi
    else
        echo "MISSING $t (run scripts/ci_local.sh $CXX first)"
        fail=1
    fi
done
echo "QUICK_CI_EXIT=$fail"
exit "$fail"
