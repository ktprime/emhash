# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Fixed
- Tests: add `tests/unit/test_emilib1m.cpp` covering CRUD, iteration, copy/move, erase/reuse and differential random operations for the opt-in emihmap1m variant; register it in CI
- CI/bench: smoke-build and run `bench/udm_ab/emhash9_bench.cpp` (`--contig hit`) in the benchmark job; document which `bench/udm_ab/` helpers are local vs upstream UDM reference scripts
- Docs: add an engineering-notes index with statuses, mark the 2026-09-19 benchmark framework report as a historical snapshot, clarify that the absolute performance tables pre-date the 2026-12-19 optimizations, fix stale debug-harness comments, and refresh FAQ tested-compiler wording
- Chore: move one-off historical scripts `int64_t_int.py` and `patch_mbench.py` into `scripts/archive/`
- `mbench`: single-run CSV/JSON rows now report `Median` = `Time` instead of 0 (including per-case `--output-dir` files), and `--iter` aggregation groups rows by operation count too so the size-tiered `randomFind` tiers are no longer merged
- `tests/memory/test_sanitizer.cpp`: the consistency fixture no longer computes `k * 3` in signed `int` (UBSan overflow), so the clang ASan/UBSan smoke run is clean
- `emhash3::HashSet`: bucket metadata was stored in a never-constructed `std::pair<KeyT, size_type>`, so GCC's lifetime DSE (`-O1` and above) discarded the metadata stores and every string-key lookup/erase missed. Buckets now keep the key in aligned raw storage that is constructed only while the slot is live. `rehash()` was rebuilt as a single placement pass (the old two-pass scheme parked deferred buckets in the metadata of buckets not yet visited), and `insert_unique()` now uses an empty main slot before falling back to the collision area.
- `emilib3`: including `emihset3.hpp` before `emihmap3.hpp` caused redefinitions of `EMH_DEFAULT_LOAD_FACTOR`, `simd_empty/delete/filled` and `simd_bytes`; shared state/SIMD constants and macro definitions are now guarded independently of include order.

### Added
- `bench/multi_map_bench.cpp` / `udm_bench`: self-contained multi-map comparison modeled on UDM's README panels (build, 50%-hit find, fixed-size churn, iteration and approximate memory), with isolated child processes, octave measurements and CSV output for std/UDM/boost/emhash/emilib maps
- CTest category labels (`unit`/`memory`/`stress`/`attack`) and per-test timeouts; `quick_test`/`stress_test`/`attack_test` now select by label instead of name regex
- Google Benchmark coverage for emhash9, emilib4, emilib2/3 sets and emhash9 string keys; nightly runs 3 repetitions, records commit/compiler/CPU metadata and compares per-benchmark medians via `scripts/compare_benchmark.py` with a 20%/5% noise floor
- `tests/unit/test_lru.cpp`: CRUD, iteration, copy/move, capacity eviction and TTL expiry for `lru_size.hpp`/`lru_time.hpp`, registered in `.github/test-list.sh` and the nightly coverage report
- `emhash3::HashSet` joined the shared integer and string set test matrices, including `insert_unique`
- `tests/unit/test_api_contract.cpp`: per-implementation heterogeneous `find`/`at`/`erase`/`try_get` compile matrix plus runtime emhash6/9 checks; new emhash3 non-trivial-key lifetime, emhash9 iterator-erase and emilib4 lifecycle tests
- `scripts/check_header_self_containment.sh`: every public header compiles standalone, supported map/set headers compile in forward and reverse include order, and the `EMILIB1_META32` opt-in variant compiles and runs; wired into the CI registration job
- Release artifacts now include `emhash.hpp.sha256`; `scripts/ci_local.sh` runs the same unit+memory list as CI via `.github/test-list.sh`, and `check_ci_registration.py` verifies that each job actually expands the arrays in build/run loops or CMake targets

### Changed
- **Breaking:** the `HashMap` namespace in `emihmap1.hpp` was renamed from `emilib` to `emilib1` (matching the header name and the `emilib2`/`emilib3`/`emilib4` siblings; the `EMILIB1_META32` variant in `emihmap1m.hpp` already lives in `emilib1m`); tests, benchmarks, tools and docs were updated
- Removed the experimental `emihmap1d.hpp` append-only variant (`EMH_MAP1_APPEND_ONLY`), its standalone test and all active references (historical optimization notes keep the record); unified benchmarks showed it was consistently slower than `emihmap1` on reads, writes and iteration
- `emihmap1` write-path optimization: `rehash()` scans the old state array group-wise with SIMD masks instead of one scalar check per bucket (fewer instructions and ~10% fewer branches), `_erase()` stores `EDELETE` directly, and the redundant prefetch before `find_empty_slot()`'s placement is removed. Paired A/B on WSL g++-16/clang++-20 (100k): int64 `insert` +6~10%, `erase_all` +8~9%, `churn` +7~9%, string `insert` +6% and `churn` +3% (g++), 1M int64 `insert` +8~11%; find/iterate unchanged (`insert_erase` +1~5% on clang, ~-4% on g++ from the code-layout shift)
- `emihmap1m`: dropped the per-slot `_erase_hints` array (metadata down from 6B to 2B per bucket) and merged overflow counter/offset writes; iterator erase re-derives the home bucket from the erased key. Paired A/B improved the write workloads (`insert_erase`/`churn`/`insert`) on both g++-16 and clang++-20 with lookups unchanged
- emhash6/7 `at(key)` now forwards its template parameter to the lookup instead of taking `key_type`; emhash6/7 hashing/equality use a compatible key directly when the hasher/equality accepts it, and emhash9 adds heterogeneous `at`/`equal_range`/pointer-form `try_get` plus direct-hash/equality paths. README and `docs/api.md` now describe the actual per-map matrix
- `WITH_BENCHMARKS` optimization flags are target-scoped to benchmark executables, so enabling benchmarks no longer forces LTO/`-march=native`/`/arch:AVX2` on examples and tests; examples link `emhash::emhash`
- emilib3 map/set shared SIMD constants and macro guards no longer depend on include order (`emihset3.hpp` before `emihmap3.hpp` previously failed to compile); emhash `EMH_LIKELY`/`EMH_ASSUME` definitions respect existing emilib definitions in mixed-TU builds
- `emihmap1m.hpp` is explicitly marked experimental/unsupported and documented as omitted from the amalgamated header

## [1.4.1] - 2026-12-12

### Fixed
- `scripts/amalgamate.sh` never listed `hash_table9.hpp`, so the single-header `dist/emhash.hpp` shipped in 1.4.0 was missing `emhash9::HashMap` entirely; the amalgamated distribution now carries it (verified by building all nine maps from the generated header with g++ and clang)

## [1.4.0] - 2026-12-12

### Changed
- Core map surface aligned with the usual `std::unordered_map` shapes on emhash5-9 and emilib1-3: `find` returns an iterator, `count`/`erase(key)` return `size_type`, `at`/`operator[]` return mapped references, `insert` returns `pair<iterator, bool>` (or an iterator with a hint), `emplace` accepts pair/piecewise construction, and `erase(first, last)` returns an iterator. `emhash8::key_type` is no longer `const`
- Implementation extensions (legacy hash overloads, `try_get`/`try_set`/`set_get`, `insert_unique`/`emplace_unique`) keep working by default but are hidden when `EMH_NO_NONSTD_API` is defined; internal call sites moved to private `insert_unique_impl` helpers so the strict mode still builds
- README API/feature matrices list only the standard surface; the optional extensions are documented in `docs/api.md`
- `docs/performance.md` and `docs/performance_tracking.md`: replaced the AMD 5800H / Windows 10 / GCC 11.3 numbers with WSL2 Ubuntu 22.04 / GCC 16.0.1 measurements (10M `uint64_t` keys, best of 3, `volatile` sink so no timed loop is optimized away, 9 implementations in the main table), and the high-load table reports a measured 99.9% load factor. The stale `highload_test.cpp` command was replaced with the working `quick_bench`/`comprehensive_bench` invocations
- Removed the `EMH_EXT` compile gate: `try_get`/`try_set` that were hidden inside `#ifdef EMH_EXT` blocks in `hash_table5/6/7.hpp` are now unconditionally compiled (zero runtime cost — plain inline non-virtual functions). `try_get` becomes uniform across all 8 map implementations (emhash5-7 expose both the `bool try_get(key, out&)` and `ValueT* try_get(key)` shapes); `try_set` becomes available on emhash5 in addition to emhash8 and emilib1-3
- Removed `get_or_return_default()` from `hash_table5/6/7/8.hpp` (legacy `EMH_EXT`-era convenience API, superseded by `try_get`/`at`); the dedicated LRU containers keep their own copies. README heterogeneous-lookup row corrected: `find`/`contains`/`count`/`at`/pointer-form `try_get` are open templates on every implementation and work heterogeneously with a transparent hash & equality (verified for emilib4); only heterogeneous `erase`/value-form `try_get` remain emhash8-exclusive
- API audit cleanups (2026-10): (1) removed emhash8's ambiguous pointer-form `try_get(key, uint64_t key_hash)` — for integral value types it made `try_get(key, val)` an ambiguous call (compile error in multi-header builds, silently wrong overload elsewhere); the 3-arg `try_get(key, out, hash(key))` and the plain forms remain. (2) emilib1-3 maps and emilib2/3 sets: the raw-bucket `_erase(size_t)` is now private (a bare int argument silently converted to a bucket index and erased the wrong element); the public fast-erase surface is `_erase(const_iterator)`/`_erase(iterator)`. (3) emilib range `insert(first, last)` and emilib3's range constructor are SFINAE-constrained to real iterators, so `insert(3, 4)` is now a compile error instead of int-as-iterator UB. (4) Verified `merge` (emhash5-8, emilib1-3) and set `erase_if`/`merge` against `std::unordered_map`/`std::unordered_set` ground truth (300 randomized rounds + 5000-element rehash-heavy runs) — all correct; the previously documented key-loss/runtime-issue footnotes were removed from the README matrices
- `bench/martin_bench.cpp`: case 1-8 APIs take the hash map type as a template parameter, matching cases 9-15; each case function constructs its own table after the `show_name` filter

### Added
- `tests/unit/test_std_subset.cpp`: every map is compiled with `EMH_NO_NONSTD_API` and the test asserts the hidden extensions are gone while the standard surface keeps working; registered in `scripts/ci_local.sh`, `.github/test-list.sh` and the CI matrices
- Compile-time contract additions in `tests/unit/test_api_contract.cpp` for the standard modifier shapes: `insert`/`emplace`/`erase` return types, converting `insert`, hint `insert`, piecewise `emplace` and range `erase`
- Container-level `size_type` on emhash5-9 and emilib1-3; `hash(key)` + `find_with_hash(key, hash)` is the portable precomputed-hash pair on emhash5-9
- `bench/martin_bench.cpp`: case registry with `-DMB_ONE_MAP=<id|index>` compile-time trimming (also `cmake -DMB_ONE_MAP=...` and `make mb ONE=...`), so one map's instantiations can be built at a time; emhash9 joins the map registry
- emhash9 added to `bench/bstring.cpp`, `bench/buint64.cpp`, `bench/tbench.cpp`, `bench/hash_join.cpp`, `bench/hash_join2.cpp` and `bench/comprehensive_bench.cpp`; CMake exposes the `MB_ONE_MAP` option, adds the `jbench` target and treats OpenMP as optional
- Range constructor `(first, last)` for `emilib2::HashSet` (emilib3 already had one); emilib sets' range constructors are constrained to real iterators
- API-parity backfill across implementations (no behavioral cost): `hash_function()`/`key_eq()` accessors on emilib1-4 maps and emilib2/3 sets; `emplace_hint` (hint accepted and ignored) on emilib1-4 maps and emilib2/3 sets; `insert_unique(value_type)` overload on emilib1-4 maps; void `_erase` fast-erase on `emhash8::HashMap`/`emhash8::HashSet`/emilib4; single-element `erase(it)` now returns the iterator to the next element on emilib1-4 maps and emilib3 set (advancing before erasing, the same code path as a normal `++` walk)
- `iterator` -> `const_iterator` conversion on emilib1/2/3 maps and emilib3 set is now implicit (required by the standard container convention; it was `explicit`)
- Custom allocator support for `emilib1-4` maps (`emihmap1-4.hpp`): trailing `AllocT` template parameter (default `std::allocator<std::pair<KeyT, ValueT>>`), allocator-extended constructors (`(alloc)`, `(n, alloc)`, `(n, lf, alloc)` where applicable, `(map, alloc)` copy/move forms), `get_allocator()`, `select_on_container_copy_construction` and `propagate_on_container_copy_assignment` handling. Raw blocks are routed through the rebound allocator: emihmap1 splits pairs/states, emihmap2/4 keep the single pairs-first block as `PairT` elements, and emihmap3 allocates via a `max_align_t` rebound so its SIMD-aligned state bytes keep the 16-byte alignment malloc previously guaranteed
- `mbench`: all cases are written to `mbench_results.csv` by default (CSV in text mode, JSON with `--format=json`, now including the median column); `--output-dir=DIR` appends one CSV per case (`DIR/<NN>_<case>.csv`) for per-workload charts; `--output=` disables the file. `bench/CMakeLists.txt` generates a standalone `mbench` Visual Studio solution

### Removed
- Obsolete `include/emilib/emihmap1_opt.hpp` (namespace `emilib1_opt`, 1094 lines) and its manual benchmark `bench/bench_emihmap1_opt.cpp`: an undocumented experimental emihmap1 variant, registered in no CMake target and superseded by the allocator-aware `emihmap1.hpp`

### Fixed
- `emhash/version.hpp` exposes its C++ constants under MSVC by checking `_MSVC_LANG` as well as `__cplusplus`; the previous check left `emhash::version_*` unavailable in normal MSVC C++17 builds
- `emhash/version.hpp` now matches the root `VERSION` (1.3.0); a new `scripts/check_version.py` gate keeps C++ macros, README release references and release tags synchronized, and the amalgamated header now includes version metadata
- `emihmap3.hpp`: the raw block was rebound through `std::max_align_t` to obtain SIMD-state alignment, but `max_align_t` is only 8B-aligned on MSVC/x64 (`long double == double`), so `polymorphic_allocator`/`std::allocator` handed back 8B-aligned blocks and the unconditionally used `_mm_load_si128` faulted (0xC0000005) on the first `rehash` under MSVC /O2 — `test_allocator` failed on 5 CI jobs. Rebind to an explicit `struct alignas(64) AlignedBlock` instead (sizeof == alignment, covers SSE2/AVX2/AVX512 state alignment on every compiler)
- `emihmap4.hpp`: `unchecked_emplace_with_rehash` and `clone` could `free(nullptr)`-style deallocate through the new allocator path without a null guard (harmless with `free`, UB with `allocator_traits::deallocate`)
- `emilib` on MSVC: `EMH_UNLIKELY`'s `__assume` branch expanded `!condition` without parentheses, so `EMH_UNLIKELY(a == b)` became `(!a) == b` — a `C2446` error for nullptr comparisons and a wrong hint for every misaligned-key check; use `!(condition)`. `#pragma GCC diagnostic` blocks in `emihmap1/1d/1m/2/3` and `emihset2/3` are now guarded with `__GNUC__`/`__clang__` (MSVC `C4068`), and the MSVC benchmark options add `/utf-8` so UTF-8 comments in `bench/util.h` no longer produce a spurious `C1020`

## [1.3.0] - 2026-10-15

### Added
- Compile-time API contract test (`tests/unit/test_api_contract.cpp`) asserting the shared surface of all 8 map implementations and 5 sets, including the `try_emplace` zero/one/multi-argument forms (issue #104 guard) and pinned documented deviations
- `scripts/check_ci_registration.py` plus a fast-forward CI `registration` job: every unit/memory test must be compiled and run in the build, asan, coverage and windows-msvc jobs
- Heterogeneous lookup for `emhash8::HashMap`: transparent-hash overloads (`find`/`contains`/`count`/`at`/`erase`/`try_get`) accepting `string_view`/`char*` keys (find-hit ~43% faster than temporary-string construction)
- `bench/framework` and `bench/emilib_bench` benchmark suites, A/B scenarios and a callgrind instruction probe for layout-noise-free regression evidence
- README "Development Conventions": performance evidence grading, optimization acceptance rule, cross-implementation sync checklist

### Changed
- `hash_table8.hpp` optimizations (borrowed from martinus/unordered_dense): shared empty-index sentinel with lazy allocation (default construction 63ns → 0.4ns, zero allocations), ADL `swap`, opt-in `EMH_POD_HASH` byte-hashing for 8/12/16-byte trivially-copyable keys, precomputed-hash lookup path
- CI: fixed 10 registration gaps — `test_ht8_optimizations`/`test_ht8_hetero` now run in asan and coverage jobs, `test_api_coverage` and both ht8 tests added to windows-msvc, three compiled-but-never-run tests now executed

### Fixed
- [#104](https://github.com/ktprime/emhash/issues/104): `HashMap::try_emplace` failed to compile with zero or multiple mapped-value constructor arguments on `hash_table5-8`; the value is now constructed in place from the argument pack and only when the key is absent
- `hash_table7.hpp` hardening: CTZ byte-swap width matched to `sizeof(size_t)` (32-bit safe), power-of-two metadata invariants documented and asserted, dead code removed

## [1.2.0] - 2026-07-15

### Added
- `VERSION` file at repo root for build scripts to read the current version
- `docs/adr/` directory with initial 4 ADRs (open addressing, emhash8 layout, no-tombstone emhash7, header-only)
- `docs/performance_tracking.md` for tracking benchmark results across versions
- `.github/workflows/format-check.yml` — clang-format LLVM style check on PRs
- `.github/workflows/release.yml` — automatic GitHub Release creation on tag push
- `.github/workflows/ci.yml` — added `compat` job with C++20/23 standard compatibility testing
- `.github/dependabot.yml` — monthly GitHub Actions dependency updates
- `.github/CODEOWNERS` — default code owner assignment
- `.github/stale.yml` — auto-close inactive issues after 90 days
- `.editorconfig` — consistent editor settings across IDEs
- CMake: version from `VERSION` file, `emhashConfigVersion.cmake`, complete header list
- `conanfile.py` — Conan package manager support
- `scripts/vcpkg/` — vcpkg port definition (ready for submission)
- `scripts/amalgamate.sh` — generate single-header distributions
- `docs/mkdocs.yml` — MkDocs Material configuration for documentation site
- Doxygen class-level documentation for `hash_table7.hpp` and `hash_table8.hpp`
- Cross-links from README to new docs/adr/ and PERFORMANCE_TRACKING.md
- `docs/faq.md` — Frequently asked questions
- `docs/migration_guide.md` — Migration guide from std::unordered_map
- `scripts/pre-commit.sh` — Git pre-commit hook for clang-format checking
- `docs/examples/CMakeLists.txt` — CMake build for all examples + quick_bench
- Method-level Doxygen for `hash_table8.hpp` core API (contains, try_get, try_set, insert_unique, set_get, erase)
- `THIRDPARTY_LICENSES.md` — aggregated license summary for all `thirdparty/` dependencies
- `tests/common/` — shared test infrastructure (doctest.h, hashers.hpp, maps.hpp, msan_unpoison.hpp, trackers.hpp, utilities.hpp)
- MSan unpoison header (`tests/common/msan_unpoison.hpp`) injected via `-include` to suppress false positives from uninstrumented libc++ `std::cout`/`std::cerr`
- `.github/msan-suppressions.txt` — explicit MSan suppression list
- CI: 80% line coverage gate (lcov + bc) and 20% benchmark regression gate against `benchmark-baseline` artifact

### Changed
- `dist/` added to `.gitignore` for amalgamated outputs
- Test directory reorganized from `verify/` into `unit/` / `memory/` / `stress/` / `attack/` / `fuzz/` / `debug/` / `bench/` / `common/` / `archive/` categories for clearer separation of concerns
- Test framework migrated to doctest with `TEST_CASE_TEMPLATE` parameterized over all hash map/set implementations
- CI matrix tightened: removed C++20 job (kept C++17 and C++23); MSan test list now covers `unit/test_crud.cpp`, `memory/test_string_key_leak.cpp`, `memory/test_sanitizer.cpp`, `memory/test_lifecycle_audit.cpp`
- Windows MSVC builds use explicit target lists instead of `.exe` globbing
- CI configuration updated to reference new test file paths (`unit/`, `memory/`, `stress/`, `attack/`) instead of deprecated `verify/`
- All compilation commands include `-Icommon` flag to resolve `doctest.h`
- clang-format-18 enforcement tightened across `include/` (excluding `sse2neon.h`)
- Renamed `index` parameter to `slot` in `hash_set8.hpp` and `hash_table8.hpp` to silence `-Wshadow`
- Pragma-wrapped `size_t` typedefs in `emihmap`/`emihset` headers to silence `-Wshadow`/`-Wunneeded-internal-declaration`

### Fixed
- MSan use-of-uninitialized-value in `hash_table5.hpp` `at()` method (switched from `size_type` to `int` for negative comparisons in `find_or_kickout`)
- MSan false positives caused by `std::cout`/`std::cerr` internal state set up by uninstrumented libc++ — resolved by injecting unpoison header via `-include`
- Uninitialized bucket fields after `clear()` in `hash_table5/6/8` and `hash_set8` — buckets now reset to `INACTIVE` state
- MSan UB from `memcpy`/`memset` of non-trivially copyable types (e.g., `std::string`) — bucket fields now initialized individually; `-Wclass-memaccess` resolved by casting pointers to `char*`
- UB in `emilib/hash_set2/4` `bInCacheLine` flag — combined with `is_trivially_copyable<KeyT>` guard to avoid UB with non-trivial keys
- Tail sentinels `memset`/`memcpy` without `is_trivially_copyable` guard — non-trivial types now only initialize `.second` field
- Sentinel memory leak in `emihmap1`/`emihmap3` `clone()` when `_num_buckets` differed — old sentinel explicitly destructed before resetting `_num_buckets` to 0
- 32-bit GCC crash from `__builtin_ctzl` on 64-bit masks — replaced with `__builtin_ctzll` throughout `emilib`/`emihset`
- emilib2 `HashSet` `_erase` modulo-on-`State::EEMPTY` bug causing size mismatch and SIGSEGV on 32-bit — fixed by direct state comparison and leftward empty-state propagation
- `-Wshadow` and `-Wunneeded-internal-declaration` warnings across 12 header files
- clang-format-18 violations in `emihset2.hpp`, `emihmap2.hpp`, `hash_table6.hpp`
- Tracked build artifacts removed from working tree and `.gitignore` hardened

### Known Issues (tracked via `doctest::skip`)
- (none — `emhash6/7 merge` and `emilib2/3 set merge/erase_if` were verified correct in 2026-10 against `std::unordered_map`/`std::unordered_set` ground truth, 300 randomized rounds plus 5000-element rehash-heavy runs; the previously documented key-loss/runtime issues no longer reproduce)
- `erase_if` predicate signature unification across map implementations
- `emhash8::HashMap::insert_unique` key=0 deduplication failure — see `tests/fuzz/reproduce_emhash8_bug.cpp`

### Notes
- Source-level additions are non-breaking; the public API of existing hash map implementations is unchanged
- `doctest::skip` markers are temporary; tracked in `docs/OPTIMIZATION_RECOMMENDATIONS.md` as P0.3

## [1.1.0] - 2026-06-13

### Changed
- Reorganized test directory: merged `test/` into `tests/` with subcategories (verify/stress/attack/debug/fuzz/bench)
- Renamed `tests_new/` to `tests/` for clarity
- Fixed build scripts to support Linux/macOS/Windows (gcc/clang)
- Fixed CMakeLists.txt MSVC compatibility for bench and debug targets
- Added `-I../bench` include path for bench tests (resolves `util.h` not found)

### Fixed
- Fixed 128-bit multiplication fallback in `bench/util.h` and `martin_bench.cpp` for 32-bit platforms
- Fixed `pb_ds` header include in `ebench.cpp` for clang compatibility
- Fixed `build_tests.ps1` hardcoded WSL path issue
- Fixed `run_all.sh` hardcoded `/tmp/` path and `timeout` command for macOS
- Fixed `.gitignore` entries for test binaries

### Added
- Restored `test/main.cpp` as `tests/verify/test_main.cpp`
- Added `test_hashset_allocator.cpp`, `test_emilib_comprehensive.cpp`, `test_size_sweep.cpp` from old `test/`
- Added `test_bad_hash_stress.cpp`, `test_probe_bug.cpp`, `test_probe_coverage.cpp`, `test_debug_find.cpp`, `test_repro_collision.cpp`
- Added GitHub Actions CI workflow (`.github/workflows/ci.yml`)
- Added `examples/` directory with basic_map, basic_set, custom_allocator, custom_hash examples
- Added `.clang-format` configuration
- Added `CONTRIBUTING.md`
- Added `CHANGELOG.md`

## [1.0.1] - 2025-12-01

### Fixed
- Fixed fuzz test build failures
- Fixed CMake reserved target name conflict

## [1.0.0] - 2025-11-15

### Added
- Initial public release
- hash_table5: Robin-hood probing hash map
- hash_table6: Linear probing hash map
- hash_table7: Quadratic probing hash map
- hash_table8: Optimized flat hash map
- hash_set2/3/4/8/81: Hash set implementations
- emilib2s/2ss/2o: Alternative hash map implementations
- Comprehensive benchmark suite
- Third-party comparison benchmarks

[Unreleased]: https://github.com/ktprime/emhash/compare/v1.4.1...HEAD
[1.4.1]: https://github.com/ktprime/emhash/compare/v1.4.0...v1.4.1
[1.4.0]: https://github.com/ktprime/emhash/compare/v1.3.0...v1.4.0
[1.3.0]: https://github.com/ktprime/emhash/compare/v1.2.0...v1.3.0
[1.2.0]: https://github.com/ktprime/emhash/compare/v1.1.0...v1.2.0
[1.1.0]: https://github.com/ktprime/emhash/compare/v1.0.1...v1.1.0
[1.0.1]: https://github.com/ktprime/emhash/compare/v1.0.0...v1.0.1
[1.0.0]: https://github.com/ktprime/emhash/releases/tag/v1.0.0
