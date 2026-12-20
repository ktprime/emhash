#!/usr/bin/env bash
# =============================================================================
# Shared test list for CI jobs (Single Source of Truth).
#
# This file defines all test targets that CI builds and runs. Every job that
# needs the test list sources this file instead of inlining its own copy:
#
#   source "$GITHUB_WORKSPACE/.github/test-list.sh"
#   for f in "${UNIT_TESTS[@]}"; do ...; done
#
# scripts/check_ci_registration.py enforces consistency:
#   - every tests/{unit,memory,stress,attack}/test_*.cpp must appear in the
#     matching array below (and vice versa);
#   - build/asan (ci.yml) and coverage/msan (nightly.yml) must consume the
#     arrays; windows-msvc must reference all four arrays.
#
# Special flags applied by the consuming jobs:
#   ATTACK_TESTS             require -DEMH_SAFE_PSL
#   test_complex_conditions  requires -pthread
# =============================================================================

# Unit tests — functional correctness (doctest, fast), live in tests/unit/
UNIT_TESTS=(
    test_crud
    test_full_api
    test_copy_move
    test_iterators
    test_iterator_invalidation
    test_edge_cases
    test_string_keys
    test_special_keys
    test_reserve_clear
    test_allocator
    test_hashset
    test_stress_correctness
    test_small_data
    test_api_coverage
    test_api_contract
    test_std_subset
    test_emilib_lifecycle
    test_ht8_optimizations
    test_ht8_hetero
    test_emhash9
    test_lru
    test_emilib1d
    test_emilib1m
)

# Memory tests — sanitizer + leak + lifecycle (doctest), live in tests/memory/
MEMORY_TESTS=(
    test_string_key_leak
    test_lifecycle_audit
    test_sanitizer
)

# Stress tests — high-load + million-scale correctness, live in tests/stress/
STRESS_TESTS=(
    test_stress_all
    test_highload
    test_bad_hash
    test_reserve_fix
    test_million_stress
    test_complex_conditions
)

# Attack tests — hash collision hardening (require -DEMH_SAFE_PSL), tests/attack/
ATTACK_TESTS=(
    test_hash_attack
    test_collision_hardening
)

# Debug binary — built in the build job only (kept out of sanitizer jobs)
DEBUG_TESTS=(
    debug_all_maps
)

# Unit + memory tests with their source dir prefixed; used by the build/asan
# loops that compile every fast test with uniform flags.
FAST_TESTS=( "${UNIT_TESTS[@]/#/unit/}" "${MEMORY_TESTS[@]/#/memory/}" )
