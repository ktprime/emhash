#!/usr/bin/env bash
# =============================================================================
# Shared test list for CI jobs (Single Source of Truth).
#
# This file defines all test targets that should be built and run across CI
# jobs (build, asan, coverage, cmake, windows-msvc). Each job may subset the
# list but should not add tests that are absent here.
#
# Lists are derived from the filesystem so they cannot drift from
# tests/CMakeLists.txt (which registers the same globs) or from the local
# gate scripts/ci_local.sh (which also globs unit/*.cpp).
#
# Usage in CI:
#   source .github/test-list.sh
#   for src in "${UNIT_TESTS[@]}"; do
#       $CXX $FLAGS unit/${src}.cpp -o ${src}
#   done
#
# Special flags: tests in ATTACK_TESTS require -DEMH_SAFE_PSL.
# =============================================================================

_test_names() {
    git ls-files "$1" | sed -e 's|.*/||' -e 's|\.cpp$||'
}

# Unit tests — functional correctness (doctest, fast)
UNIT_TESTS=( $(_test_names 'tests/unit/*.cpp') )

# Memory tests — sanitizer + leak + lifecycle (doctest)
MEMORY_TESTS=( $(_test_names 'tests/memory/*.cpp') )

# Stress tests — high-load + million-scale correctness
STRESS_TESTS=( $(_test_names 'tests/stress/*.cpp') )

# Attack tests — hash collision hardening (require -DEMH_SAFE_PSL)
ATTACK_TESTS=( $(_test_names 'tests/attack/*.cpp') )

# Debug test — built in the build job only (kept out of sanitizer/coverage jobs)
DEBUG_TESTS=(
    debug_all_maps
)
