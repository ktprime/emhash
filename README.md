# emhash

> High-performance, memory-efficient C++ open addressing flat hash table

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)
[![C++ Standard](https://img.shields.io/badge/C%2B%2B-17%2F20%2F23-blue.svg)](https://en.cppreference.com/)
[![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux%20%7C%20macOS-lightgrey.svg)]()
[![CI](https://github.com/ktprime/emhash/actions/workflows/ci.yml/badge.svg)](https://github.com/ktprime/emhash/actions/workflows/ci.yml)
[![Version](https://img.shields.io/badge/version-1.4.1-green.svg)](https://github.com/ktprime/emhash/releases)

emhash is a family of high-performance, **header-only** hash table implementations designed for maximum performance and memory efficiency. It includes several collision-resolution and memory-layout variants; choose according to your workload and validate with your own keys, values and compiler. See the benchmark notes for methodology and results.

---

## Table of Contents

- [Core Features](#core-features)
- [No Exception Support](#no-exception-support-by-design)
- [Quick Start](#quick-start)
- [Version Selection Guide](#version-selection-guide)
- [Testing](#testing)
- [Documentation](#documentation)
- [Contributing](#contributing)
- [Versioning](#versioning)
- [Third-Party Benchmarks](#third-party-benchmarks)
- [License](#license)

---

## Core Features

### Extreme Performance
- **High load factor support**: `max_load_factor()` accepts values up to **0.999** on emhash5-8; emhash9 clamps to the same upper bound (default 0.80). Very high load factors can increase probing and are workload-dependent.
- **Tombstone-free variants**: emhash5-9 use repair/backward-shift or slot reuse rather than conventional tombstones; emilib2-4 use tombstone metadata and may degrade under erase-heavy churn
- **Collision strategies**: emhash5 uses hybrid linear/quadratic/bidirectional probing; other generations use group probing, chain repair or indexed dense-slot layouts
- **Cache-friendly layouts**: inline storage or split index + dense value arrays, depending on the implementation

### Memory Optimization
- **Compact layout**: Some emhash generations use separate metadata/index and value storage to reduce padding for key/value combinations with different alignment or sizes
  - The exact savings depend on the implementation, allocator and load factor; measure `sizeof(value_type)`, bucket metadata and capacity for your key/value types
- **Dynamic shrinking**: `shrink_to_fit()` releases unused memory

### No Exception Support (by design)
The containers **do not support exceptions** — the exception machinery is removed for performance:

- No `try`/`catch`/`throw` anywhere in the headers; they compile cleanly with `-fno-exceptions` (enforced by [scripts/check_no_exceptions.sh](scripts/check_no_exceptions.sh))
- **No-throw contract**: key/value construction, copy, move and destruction, hashers, equality comparators and allocators must not throw. Throwing from any of them is a contract violation and terminates the process (direct crash via `noexcept`/`std::terminate`); no exception is propagated and no exception-safety guarantee is provided
- `at()` on a missing key and allocation failures in malloc-based containers crash the process directly (`EMH_CRASH` / `__builtin_trap`) instead of throwing — use `find()` or `try_get()` when a key may be absent
- There is no rollback of partially constructed/inserted elements when a contract violation occurs

### Extended Features
| Feature | Description |
|---------|-------------|
| Heterogeneous lookup | With transparent hash & equality comparators, `find`/`contains`/`count` accept compatible keys such as `std::string_view` without constructing a temporary `std::string` on all listed maps; `at` is templated on emhash5-9 and emilib1-4. Heterogeneous `erase(key)` is available on emhash6-9 — see the feature matrix and footnotes |
| **LRU Mode** | Enable LRU cache optimization with `EMH_LRU_SET`, or use the dedicated [lru_size.hpp](include/emhash/lru_size.hpp) / [lru_time.hpp](include/emhash/lru_time.hpp) caches |

### Recent Changes (1.4.x)
- **emhash9**: group-index map — 88-byte blocks of 16 SIMD-compared fingerprints with per-hash-class overflow counters, backed by a dense pairs vector ([hash_table9.hpp](include/emhash/hash_table9.hpp))
- **emhash3 set hardening**: bucket keys now live in aligned raw storage and are constructed only while the slot is live; `rehash()` is a single placement pass. `emhash3::HashSet` joined the shared integer/string set matrices
- **LRU coverage**: [lru_size.hpp](include/emhash/lru_size.hpp) / [lru_time.hpp](include/emhash/lru_time.hpp) are exercised by [test_lru.cpp](tests/unit/test_lru.cpp) (CRUD, iteration, copy/move, eviction, TTL)
- **Custom allocators** on emilib1-4 maps (trailing `AllocT` template parameter, allocator-extended constructors)
- **API audit**: standard core surface plus `try_emplace` coverage with explicitly documented deviations, enforced by compile-time [contract tests](tests/unit/test_api_contract.cpp); define `EMH_NO_NONSTD_API` for a std-only surface
- **Amalgamated header**: `dist/emhash.hpp` now carries all nine maps, verified by the CI amalgamation gate

### Platform Support
- **Operating Systems**: Windows, Linux, macOS
- **Processors**: x86_64 (Intel/AMD), ARM64 (including Apple Silicon)
- **Compilers**: GCC, Clang, MSVC (C++17/20/23)

---

## Quick Start

### 1. Include Header

emhash is **header-only** — no compiled library is required:

```bash
# Option A: Copy headers without a build system. Keep config.hpp next to the
# emhash headers (some implementations include it), and copy include/emilib
# too if you use emilib maps. Alternatively, use the amalgamated emhash.hpp.
cp -r include/emhash /your/project/include/

# Option B: Clone and include
git clone https://github.com/ktprime/emhash.git
# Then add -I/path/to/emhash/include to your compiler flags

# Option C: CMake FetchContent (no install needed)
# Add to your CMakeLists.txt:
#   include(FetchContent)
#   FetchContent_Declare(emhash GIT_REPOSITORY https://github.com/ktprime/emhash.git GIT_TAG v1.4.1)
#   FetchContent_MakeAvailable(emhash)
#   target_link_libraries(your_target PRIVATE emhash::emhash)

# Option D: CMake find_package (after install)
# cmake -B build -DCMAKE_PREFIX_PATH=/path/to/emhash-install
# In CMakeLists.txt: find_package(emhash REQUIRED CONFIG)
#   target_link_libraries(your_target PRIVATE emhash::emhash)
```

```cpp
#include "emhash/hash_table7.hpp"  // Or emhash/hash_table[5-9].hpp
```

### 2. Basic Usage

```cpp
#include "emhash/hash_table7.hpp"
#include <iostream>

int main() {
    // Create and reserve space
    emhash7::HashMap<int, std::string> map;
    map.reserve(100);

    // Insert elements (multiple ways)
    map[1] = "one";
    map.emplace(2, "two");
    map.insert({3, "three"});

    // Find element
    auto it = map.find(2);
    if (it != map.end()) {
        std::cout << "Found: " << it->second << "\n";
    }

    // Access with a bounds-checked lookup
    std::cout << "Value: " << map.at(3) << "\n";

    // Iterate
    for (const auto& [key, value] : map) {
        std::cout << key << " => " << value << "\n";
    }

    return 0;
}
```

### 3. Advanced Usage

```cpp
// Custom key type
struct Point {
    int x, y;
    bool operator==(const Point& other) const {
        return x == other.x && y == other.y;
    }
};

struct PointHash {
    size_t operator()(const Point& p) const {
        return std::hash<int>()(p.x) ^ (std::hash<int>()(p.y) << 1);
    }
};

emhash7::HashMap<Point, std::string, PointHash> point_map;

// C++20 using Lambda
#if __cplusplus >= 202002L
auto hash = [](const Point& p) { return std::hash<int>()(p.x + p.y); };
auto eq = [](const Point& a, const Point& b) { return a.x == b.x && a.y == b.y; };
emhash7::HashMap<Point, int, decltype(hash), decltype(eq)> map(0, hash, eq);
#endif
```

More examples: [docs/examples/](docs/examples/)

---

## Version Selection Guide

### 30-Second Quick Guide

> **If you're not sure which version to use, start with `emhash7`** — no tombstones means stable performance under mixed insert/erase workloads, with native high load factor support (0.9+).

Choose by your **primary workload pattern**, not key type:

```
What is your primary workload?
  ├─ Mixed (insert + find + erase) → emhash7 (no tombstones, stable at high LF)
  ├─ Find/erase-heavy →
  │     ├─ Integer keys → emhash6 (bitmask-accelerated empty-slot search)
  │     └─ String/large KV types → emhash8 (dense pairs, cache-friendly)
  ├─ Iteration-heavy → emhash8 (dense pairs array, sequential scan)
  ├─ Insert-heavy, large tables → emhash9 (SIMD fingerprint groups, dense pairs)
  └─ Small tables (< 1K elements) → emhash5 (small-size optimization)

Consider emilib2 (Swiss Table) if:
  - You need maximum find throughput at scale (1M+ elements) on GCC
  - Your workload is read-heavy with minimal erase (tombstone accumulation degrades mixed workloads)
  - Note: insert performance is significantly slower on Clang vs GCC
```

### Detailed Comparison

| Version | Best For | Key Strengths | Weaknesses |
|---------|----------|---------------|------------|
| **emhash5** | Small tables, memory-constrained | Small-size optimization (`EMH_SMALL_SIZE`), 3-way hybrid probing | Slower than emhash6 at high load factor |
| **emhash6** | Find/erase-heavy, integer keys | Bitmask-accelerated empty-slot search; often competitive for find/erase-heavy integer workloads | Extra memory for bitmask array; benchmark on your workload |
| **emhash7** | General purpose, mixed workloads | Chain repair on erase (no tombstones), stable at 0.9+ LF | Erase slightly slower than emhash5/6 |
| **emhash8** | Iteration-heavy, large KV types | Split-index + dense pairs, sequential iteration, fast copy/move | Extra memory for separate index array |
| **emhash9** | Insert-heavy, large tables (new) | 16-slot SIMD fingerprint groups + overflow counters, dense pairs iteration | New & less battle-tested; swap-erase reorders iteration |
| **emilib2/3** | Read-heavy at scale (GCC) | SIMD group probing (16 buckets/cycle), excellent iteration | Tombstone accumulation under mixed workloads; insert slower on Clang; **emilib2ss may hang under extreme hash collision attack** — use emilib2o or emilib2s |
| **emilib4** | Experimental Swiss-table variant | Fast insert on Clang, dense iteration | Tombstone accumulation (no backward shift); fixed LF 0.875 |

### Support Levels

- **Stable / supported**: emhash5–8 maps, emhash2/3/4/8 sets, emilib1–3 maps, emilib2/3 sets.
- **New / less battle-tested**: emhash9 map — dedicated tests and benchmarks, but a shorter production track record.
- **Experimental**: emilib4 map — see [ADR 007](docs/adr/007-emihmap4-swiss-table-experiment.md).
- **Opt-in / unsupported**: `emihmap1m` is selectable only through `EMILIB1_META32`; it has basic correctness tests (`test_emilib1m`) but no dedicated benchmarks and may change without notice.

### Feature Matrix

| Feature | emhash5 | emhash6 | emhash7 | emhash8 | emhash9 | emilib1/2/3 | emilib4 |
|---------|---------|---------|---------|---------|---------|-------------|---------|
| High load factor (0.9+) | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ❌ |
| Heterogeneous `erase` (transparent hash) | ❌ | ✅¹ | ✅¹ | ✅ | ✅ | ❌ | ❌ |
| SIMD acceleration | ❌ | ❌ | ❌ | ❌ | ✅ | ✅ | ✅ |
| No tombstones | ✅ | ✅ | ✅ | ✅ | ✅ | ❌ | ❌ |
| Iterator category | Forward | Forward | Forward | Bidirectional | Random access | Forward | Forward |
| Dense pairs iteration | ❌ | ❌ | ❌ | ✅ | ✅ | ✅ | ✅ |

> API presence is enforced by [`tests/unit/test_api_contract.cpp`](tests/unit/test_api_contract.cpp) (compile-time contract) and audited against the headers at release time.
>
> Common map surface: `try_emplace` including the zero/multi value-arg forms (issue #104), `insert_or_assign`, `erase_if`, `contains`, `at`, `count`, `reserve`/`rehash`, `shrink_to_fit`, member `swap`, `operator==`, and custom allocator support. On emhash5-9 and emilib1-3, the core calls follow the usual `std::unordered_map` shapes: `find` returns an iterator, `count`/`erase(key)` return `size_type`, `at`/`operator[]` return mapped references, `insert` returns `pair<iterator, bool>` (or an iterator with a hint), `emplace` accepts pair/piecewise construction, and `erase(first, last)` returns an iterator. Explicit `operator!=` coverage varies in C++17; C++20/23 can synthesize it from `operator==`. All listed maps take a trailing `AllocT` and provide `get_allocator`, though not every allocator-extended constructor is identical across implementations.
>
> ¹ Transparent lookup requires both a hash and equality comparator that opt into heterogeneity. `find`/`contains`/`count` are templates on all listed maps; `at` is heterogeneous on emhash5-9 and emilib1-4. Heterogeneous `erase(key)` is provided by emhash8/9 with SFINAE constraints; emhash6/7 use an unconstrained open `erase` template and work when the hasher/equality accept the compatible key. `try_get(key, out&)` is exact-key on emhash5-7 and templated on emhash8; pointer-form `try_get(key)` is heterogeneous on emhash8/9 and emilib1-4.
>
> ² Define `EMH_NO_NONSTD_API` before including a map to hide implementation extensions and keep only the standard surface on emhash5-9 and emilib1-3. See [docs/api.md](docs/api.md#standard-only-mode) for details.
>
> Hash sets (`emhash2/3/4/8::HashSet`, `emilib2/3::HashSet`) mirror the corresponding map structures; set API surface is covered by the same contract test.

### Set Feature Matrix

| Feature | emhash2 | emhash3 | emhash4 | emhash8 | emilib2 | emilib3 |
|---------|---------|---------|---------|---------|---------|---------|
| High load factor (0.9+) | ✅³ | ✅ | ✅ | ✅ | ❌³ | ✅ |
| Custom allocator | ✅ | ✅ | ✅ | ✅ | ❌⁴ | ❌⁴ |
| SIMD acceleration | ❌ | ❌ | ❌ | ❌ | ✅ | ✅ |
| No tombstones | ✅ | ✅ | ✅ | ✅ | ❌ | ❌ |
| Bidirectional iterator | ❌ | ❌ | ❌ | ✅ | ❌ | ❌ |
| Dense storage iteration | ❌ | ❌ | ❌ | ✅ | ✅ | ✅ |

> Uniformly available on all sets (hence not listed above): `insert`, `contains`, `count`, `try_emplace` (insert-if-absent), `reserve`/`rehash`, member `swap`, `operator==`/`operator!=`. `erase_if` and `shrink_to_fit` are available on every set except emhash3 (⁵).
>
> ³ emhash2 defaults to load factor 0.95; emilib2's `max_load_factor(float)` is a no-op (fixed at 7/8 = 0.875); emilib3 accepts up to 0.999. Note the emilib2 *map* does support a settable load factor — this divergence is set-only.
>
> ⁴ emilib *maps* support custom allocators; the emilib *sets* do not take an `AllocT` template parameter.
>
> ⁵ `emhash3::HashSet` exposes the core set surface only: it has no `merge`, `erase_if`, `shrink_to_fit`, `_erase` or iterator-pair constructor.

See [Performance Overview](docs/performance.md) for detailed benchmark numbers.

---

## Testing

The test suite is in [`tests/`](tests/) and is self-contained: doctest is vendored under `tests/common/`, so no external test package is required. Building the multi-threaded tests uses the system thread library.

### Quick Start

```bash
cd tests

# Build all tests
cmake -B build && cmake --build build --config Release

# Run via custom targets
cmake --build build --target quick_test    # Unit + memory tests (fast feedback)
cmake --build build --target stress_test   # Stress tests
cmake --build build --target attack_test   # Hash attack tests
cmake --build build --target all_tests     # All tests
```

### Test Categories

| Category | Directory | Description |
|----------|-----------|-------------|
| Unit | `tests/unit/` | CRUD, iterators, copy/move, edge cases, full API coverage |
| Memory | `tests/memory/` | ASan/MSan/UBSan, leak detection, lifecycle audit |
| Stress | `tests/stress/` | High load factor, bad hash, randomized stress |
| Attack | `tests/attack/` | Hash collision attacks (constant/small-range/linear) |
| Fuzz | `tests/fuzz/` | LibFuzzer + ASan fuzzing (requires clang) |

See [tests/README.md](tests/README.md) for detailed instructions.

---

## Documentation

| Document | Description |
|----------|-------------|
| [Documentation Index](docs/index.md) | Quick links to all documentation pages |
| [Test Suite](tests/README.md) | Test organization, build instructions, coverage matrix |
| [Test Analysis & Coverage Report](docs/test_analysis.md) | Per-file coverage data, test classification, CI integration |
| [Performance Overview](docs/performance.md) | Benchmark results, high load factor performance |
| [API Reference](docs/api.md) | Constructors, methods, iterators |
| [Design Principles](docs/design.md) | Collision resolution, memory layout, implementation comparison |
| [Usage Notes](docs/usage_notes.md) | Thread safety, reference stability, iteration, large values |
| [Performance Tips](docs/performance_tips.md) | Compile flags, pre-allocation, hash selection, anti-patterns |
| [FAQ](docs/faq.md) | Frequently asked questions |
| [Migration Guide](docs/migration_guide.md) | Migrating from std::unordered_map |
| [Performance Tracking](docs/performance_tracking.md) | Version-by-version benchmark history, regression policy |
| [Architecture Decisions (ADR)](docs/adr/README.md) | Why we chose open addressing, header-only, emhash8 layout, etc. |
| [Engineering Notes](docs/index.md#engineering-notes) | Dated optimization records, A/B measurements and rejected directions |

---

## Contributing

Contributions are welcome. Before opening a pull request:

1. **Add or update tests** for any behavior change — see [tests/README.md](tests/README.md) for the suite layout and build commands.
2. **Format your code** with `clang-format` (LLVM style, see [.clang-format](.clang-format)); CI enforces this via `format-check.yml`. CMake files are excluded from formatting.
3. **Run the test suite locally** — build the tests first, then run at least the `quick_test` target.
4. PR CI gates on unit/memory tests and selected stress/attack tests (GCC, Clang, MSVC), ASan/UBSan, C++17/23 compatibility, and formatting/registration/version checks; clang-tidy is also configured in CI. Nightly runs add MSan, TSan, C++26, coverage with an 80% floor, and benchmark comparisons; benchmark regressions currently produce warnings rather than a blocking failure.

### Development Conventions

- **API contract**: emhash5-9 and emilib1-4 have their common core surface checked at compile time by [tests/unit/test_api_contract.cpp](tests/unit/test_api_contract.cpp); every implementation is included in the shared type lists of the matrix tests. Documented deviations (e.g. only emhash5 has `try_emplace(hint, ...)`) are asserted there too — flipping an assertion requires updating the documentation in the same PR.
- **Performance evidence grading**: trust conclusions in this order — allocation counts > instruction counts (e.g. valgrind callgrind) > consistent multi-compiler / multi-scale trends > single-run wall-clock numbers. Single-point ns/op comparisons are not valid regression evidence; measurement noise on typical dev machines can exceed ±10-50%.
- **Optimization acceptance**: performance changes should include interleaved A/B benchmark data; correctness fixes and simplifications do not require a speedup claim.
- **Cross-implementation sync**: when changing a shared API or invariant, update all affected implementations (currently emhash5-9 and the supported emilib maps) in the same PR and extend the shared contract/conformance tests where applicable.

---

## Versioning

- The library version lives in the [VERSION](VERSION) file; CMake, Conan and the vcpkg port read it. The C++ macros in `include/emhash/version.hpp` must match it, and `python3 scripts/check_version.py` verifies the synchronization. Individual headers may carry a `File revision` comment for their own edit history; that number is **not** the library release version.
- Releases are tagged `vX.Y.Z`; the tag must match `VERSION`, and the installed CMake package config uses `SameMajorVersion` compatibility.

---

## Third-Party Benchmarks

emhash has been validated by multiple well-known third-party benchmarks:

- **[Martin Ankerl's Hashmap Benchmark](https://martin.ankerl.com/2022/08/27/hashmap-bench-01/)** - Comprehensive performance testing
- **[Jackson Allan's C/C++ Hash Tables Benchmark](https://jacksonallan.github.io/c_cpp_hash_tables_benchmark/)** - Multi-dimensional comparison

### Benchmark Code

- [Comprehensive Benchmark](bench/comprehensive_bench.cpp) — the maintained multi-workload comparison; the older [ebench.cpp](bench/ebench.cpp) remains in `bench/`
- [Martin's 15-workload comparison](bench/martin_bench.cpp) — template-based cases, results written to `mbench_results.csv` (see [bench/README.md](bench/README.md))

### Reproducible Benchmarks

The [bench/framework/](bench/framework/) directory provides `emhash_bench` — a
zero-dependency single-workload harness with a paired A/B runner (`ab.sh` /
`ab.ps1`) for layout-noise-free regression evidence.

Current numbers live in [Performance Overview](docs/performance.md).

---

## License

This project is open-sourced under the [MIT License](LICENSE).

```
Copyright (c) 2019-2027 Huang Yuanbing & bailuzhou AT 163.com

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.
```

---

## Acknowledgments

Thanks to the following projects and authors for inspiration and comparison:

- [martinus/unordered_dense](https://github.com/martinus/unordered_dense)
- [greg7mdp/parallel-hashmap](https://github.com/greg7mdp/parallel-hashmap)
- [boostorg/unordered](https://github.com/boostorg/unordered)
- [gaujay/indivi_collection](https://github.com/gaujay/indivi_collection)
- [wyhash](https://github.com/wangyi-fudan/wyhash) — integrated directly into [config.hpp](include/emhash/config.hpp) (no external dependency required); pass `-DEMH_NO_BUILTIN_WYHASH` to use your own wyhash.h
