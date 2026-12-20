# emhash Test Code Analysis

This document maps the current `tests/` tree and the benchmark entry points.
The registered test list lives in [`.github/test-list.sh`](../.github/test-list.sh)
and is enforced by `scripts/check_ci_registration.py`, which keeps every
`tests/{unit,memory,stress,attack}/test_*.cpp` in sync with the arrays CI
consumes.

---

## 1. Directory Layout

```
tests/
├── common/          # doctest, unified type lists, hashers, leak trackers, helpers
├── unit/            # Functional correctness (doctest, fast)
├── memory/          # Leak / lifecycle / sanitizer scenarios
├── stress/          # Randomized and high-load stress
├── attack/          # Hash-collision hardening (built with EMH_SAFE_PSL)
├── fuzz/            # libFuzzer targets (optional) + regression reproducer
├── bench/           # Google Benchmark harness + local micro-benchmarks
├── debug/           # Debug harness (not registered with CTest)
├── CMakeLists.txt   # Auto-discovers unit/memory/stress/attack sources
└── README.md
```

All test binaries are doctest-based and are discovered by
`file(GLOB ...)` in `tests/CMakeLists.txt`; the compiler loops in CI read the
same file names from `.github/test-list.sh`.

---

## 2. `unit/` — Functional Correctness

| File | Purpose |
|------|---------|
| `test_crud.cpp` | Insert / find / erase / update across all 9 maps |
| `test_full_api.cpp` | Full standard API surface, including `merge` and `erase_if` |
| `test_api_coverage.cpp` | Breadth checks: comparisons, constructors, load factor, rehash, `erase_if` |
| `test_api_contract.cpp` | Compile-time contract for the shared standard surface and documented deviations |
| `test_std_subset.cpp` | Builds every map with `EMH_NO_NONSTD_API` and checks the std-only surface |
| `test_copy_move.cpp` | Copy/move construction, assignment, self-assignment, swap |
| `test_iterators.cpp` | Iterator traversal, increment, comparison, range loops |
| `test_iterator_invalidation.cpp` | Documents which operations invalidate iterators |
| `test_reserve_clear.cpp` | `reserve`, `rehash`, `clear`, `shrink_to_fit` |
| `test_edge_cases.cpp` | Empty/single-element/boundary states, max load |
| `test_special_keys.cpp` | 0, -1, `INT_MAX`, `SIZE_MAX`, duplicates |
| `test_string_keys.cpp` | String-key CRUD, copy/move, erase patterns |
| `test_small_data.cpp` | Small-size optimization (`EMH_SMALL_SIZE`) behavior |
| `test_stress_correctness.cpp` | Randomized operations checked against an oracle |
| `test_allocator.cpp` | Custom allocator support on maps where it is available |
| `test_hashset.cpp` | HashSet operations across all 6 sets |
| `test_emilib_lifecycle.cpp` | emilib object lifecycle and moved-from state |
| `test_ht8_optimizations.cpp` | `hash_table8` lazy allocation, ADL swap, `EMH_POD_HASH` |
| `test_ht8_hetero.cpp` | `hash_table8` heterogeneous lookup with `string_view` |
| `test_emhash9.cpp` | emhash9 group index, dense pairs iteration, swap-erase semantics |
| `test_lru.cpp` | `lru_size.hpp` / `lru_time.hpp`: CRUD, iteration, copy/move, eviction, TTL |

---

## 3. `memory/` — Leaks, Lifecycle and Sanitizers

| File | Purpose |
|------|---------|
| `test_string_key_leak.cpp` | LeakTracker balance for insert/erase, copy, move, rehash, 5000-entry churn |
| `test_sanitizer.cpp` | ASan/UBSan/MSan scenarios: clear, erase + reinsert, bucket boundaries, high load |
| `test_lifecycle_audit.cpp` | Construction/destruction balance for string→string maps (emhash5-8 + emilib1-3) |

These are the files the nightly MSan job and the ASan+UBSan CI job build.

---

## 4. `stress/` — Randomized and High-Load

| File | Purpose |
|------|---------|
| `test_stress_all.cpp` | Reserve(1), high load factor, rapid insert/erase, rehash, mixed workloads |
| `test_highload.cpp` | LF=0.999 fill and oscillation |
| `test_bad_hash.cpp` | Correctness under constant, small-range and linear hashers |
| `test_reserve_fix.cpp` | Regression sequences around `reserve(0/1)` |
| `test_million_stress.cpp` | Million-element map and set CRUD cycles |
| `test_complex_conditions.cpp` | Multi-threaded readers plus mixed writes (needs `-pthread`) |

---

## 5. `attack/` — Collision Hardening

| File | Purpose |
|------|---------|
| `test_hash_attack.cpp` | Correctness under constant/small-range/linear hashes with `EMH_SAFE_PSL` |
| `test_collision_hardening.cpp` | `EMH_SAFE_HASH` / `EMH_SAFE_PSL` behavior and bounded probe lengths |

Both targets are compiled with `-DEMH_SAFE_PSL` (see `.github/test-list.sh`).

---

## 6. `fuzz/` — Fuzzing and Reproducers

| File | Purpose |
|------|---------|
| `fuzz_emhash_all.cpp` | libFuzzer target over emhash5-9 maps and sets |
| `fuzz_emilib_all.cpp` | libFuzzer target over emilib1-4 maps and emilib2/3 sets |
| `fuzz_extreme.cpp` | Extreme collision / load-factor sequences |
| `fuzz_main.cpp` | Driver for non-libFuzzer (ASan) builds |
| `reproduce_emhash8_bug.cpp` | Always-built regression reproducer registered with CTest |
| `calc_hash.py` | Helper for hash value calculations |

libFuzzer targets are built only with `-DEMHASH_ENABLE_FUZZ=ON` and clang;
`reproduce_emhash8_bug` is always built.

---

## 7. Benchmarks

### 7.1 CI regression harness (`tests/bench/`)

| File | Purpose |
|------|---------|
| `emhash_bench.cpp` | Google Benchmark harness for Insert/FindHit/FindMiss/Erase/Iterate across all maps and sets; used by the nightly 20% regression gate |

The other tracked `tests/bench/*.cpp` files (`prefetch_*`, `simd_bitmask_*`,
`int_hash_*`) are local micro-benchmarks and are not registered with CMake.

### 7.2 Official benchmarks (`bench/`, root CMake targets)

The repository root is the only CMake entry (`-DWITH_BENCHMARKS=ON`):

| Target | Source |
|--------|--------|
| `ebench` | `bench/ebench.cpp` |
| `sbench` | `bench/sbench.cpp` |
| `mbench` | `bench/martin_bench.cpp` |
| `cbench` | `bench/comprehensive_bench.cpp` |
| `bs` | `bench/bstring.cpp` |
| `bi` | `bench/buint64.cpp` |
| `jbench` | `bench/hash_join2.cpp` (OpenMP when available) |
| `udm_bench` | `bench/multi_map_bench.cpp` (UDM-style multi-map comparison) |

`bench/framework/` adds the reproducible `emhash_bench` harness and the paired
A/B runner. CI configures `WITH_BENCHMARKS` and syntax-checks the eight sources,
and smoke-runs `bench/udm_ab/emhash9_bench.cpp`; the remaining `udm_ab` scripts
are upstream UDM reference copies. Actual benchmark measurements stay local
because they use `-march=native` and LTO.

---

## 8. Test Classification Summary

| Category | Files | Location | Entry point |
|----------|-------|----------|-------------|
| Unit | 23 | `tests/unit/` | `.github/test-list.sh` → `UNIT_TESTS` |
| Memory | 3 | `tests/memory/` | `.github/test-list.sh` → `MEMORY_TESTS` |
| Stress | 6 | `tests/stress/` | `.github/test-list.sh` → `STRESS_TESTS` |
| Attack | 2 | `tests/attack/` | `.github/test-list.sh` → `ATTACK_TESTS` (with `EMH_SAFE_PSL`) |
| Fuzz | 5 | `tests/fuzz/` | `-DEMHASH_ENABLE_FUZZ=ON` |
| Benchmarks | 8 + framework | `bench/` | `-DWITH_BENCHMARKS=ON` |

---

## 9. Coverage Matrix

`✅` = exercised by the shared doctest type lists; `—` = not in that list.

| Scenario | emhash5 | emhash6 | emhash7 | emhash8 | emhash9 | emilib1 | emilib2 | emilib3 | emilib4 | sets |
|----------|---------|---------|---------|---------|---------|---------|---------|---------|---------|------|
| CRUD | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Iterators | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Copy/Move | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Reserve/Clear | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| String keys | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Full API | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Custom allocator | ✅ | ✅ | ✅ | ✅ | ✅ | — | — | — | — | ✅ |
| Sanitizer | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | — |
| LeakTracker | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Lifecycle audit | ✅ | ✅ | ✅ | ✅ | — | ✅ | ✅ | ✅ | — | — |
| Stress | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | — |
| Hash attack | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | — |
| Fuzz | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | — | — |

`emhash3::HashSet` is in the shared integer/string set lists for the core
surface; tests that need `merge`, `erase_if`, `shrink_to_fit`, `_erase` or the
iterator-pair constructor use the `ExtendedIntSets` subset instead.

The opt-in `emihmap1d` / `emihmap1m` variants are outside the shared type lists;
they have dedicated standalone tests `test_emilib1d` and `test_emilib1m`
(CRUD, iteration, copy/move, erase/reuse, differential random operations).

---

## 10. Recommended Test Order

1. **Quick validation**: `cmake -B build -S tests && cmake --build build --target quick_test`
2. **Stress**: `cmake --build build --target stress_test`
3. **Attack**: `cmake --build build --target attack_test`
4. **Local CI (unit + memory tests + debug harness, g++/clang)**: `bash scripts/ci_local.sh [clang++]`
5. **Fuzzing**: `cmake -B build_fuzz -S tests -DEMHASH_ENABLE_FUZZ=ON && cmake --build build_fuzz` (clang)
6. **Benchmarks**: `cmake -B build -DWITH_BENCHMARKS=ON && cmake --build build --target mbench`

---

## 11. Code Coverage Report

Coverage is produced by the **nightly** `coverage` job
(`.github/workflows/nightly.yml`) with gcov + lcov on GCC. The job gate is
**80% line coverage** over `include/emhash/hash_*`, `include/emhash/lru_*` and
`include/emilib/*`.

### 11.1 Reproduce Locally

```bash
cd tests
cmake -B build_cov -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_CXX_FLAGS="--coverage -fprofile-arcs -ftest-coverage"
cmake --build build_cov
(cd build_cov && ctest -L emhash --output-on-failure)

lcov --capture --directory build_cov --output-file coverage.info \
     --include '*/include/emhash/hash_*' \
     --include '*/include/emhash/lru_*' \
     --include '*/include/emilib/*' \
     --exclude '*/include/emilib/sse2neon_min.h'
genhtml coverage.info --output-directory coverage_html --title "emhash coverage"
lcov --summary coverage.info
```

### 11.2 CI Integration

- Workflow: `.github/workflows/nightly.yml` → `coverage` job
- Trigger: weekly (Monday 02:00 UTC) and `workflow_dispatch`
- Test set: `.github/test-list.sh` (`FAST_TESTS`, `STRESS_TESTS`, `ATTACK_TESTS`)
- Artifacts: `coverage-html` and `coverage-info` (30-day retention)
- The job summary publishes the line/function totals and the per-file table;
  consult the latest run instead of a checked-in snapshot.

### 11.3 Files Not Measured

- `include/emilib/sse2neon_min.h` (ARM NEON → SSE2 shim), excluded from lcov
- `config.hpp` is header-only glue exercised indirectly by every map test
- The LRU caches (`lru_size.hpp`, `lru_time.hpp`) are measured through
  `tests/unit/test_lru.cpp`

### 11.4 Improving Coverage

1. **Branches**: enable `-b` in the coverage build to capture branch coverage.
2. **Compile-time variants**: add dedicated runs for `EMH_HIGH_LOAD`,
   `EMH_SAVE_MEM` and `EMH_BITSET` paths.
3. **Exception paths**: throw from value-type constructors to exercise
   `try_emplace` rollback branches.
