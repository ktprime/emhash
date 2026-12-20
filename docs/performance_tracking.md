# Performance Tracking

This document records benchmark results across emhash versions to track
performance evolution and detect regressions.

## Test Environment

| Component | Specification |
|-----------|---------------|
| CPU | AMD Ryzen 7 5800H (8 cores / 16 threads) |
| OS | WSL2 Ubuntu 22.04 (x86_64) |
| Compiler | GCC 16.0.1 (absolute tables); paired A/B also run with `clang++-20` |
| Build | `-O3 -march=native -DNDEBUG -std=c++17` |

## Baseline: commit 63f41785 (2026-12-06)

Source: [performance.md](performance.md), measured with the same harness as
[bench/quick_bench.cpp](../bench/quick_bench.cpp): 10M `uint64_t` keys and
values, 10M operations per phase after `reserve(N)`, best of 3 runs, and a
`volatile` sink consuming every result so no loop is optimized away.

> **Status**: historical baseline (1.4.0 refresh, 2026-12-12; carried into
> 1.4.1). It has not been re-measured since the 2026-12-19 `emhash7`/`emhash9`
> optimizations. Use the paired A/B checkpoints below for changes after that
> date; refresh this table with a 3-repeat median run before citing absolute
> numbers for current HEAD.

### Throughput (10M elements, integer keys, ms — lower is better)

| Operation | emhash5 | emhash6 | emhash7 | emhash8 | emhash9 | emilib2 | phmap | absl | std::unordered_map |
|-----------|---------|---------|---------|---------|---------|---------|-------|------|--------------------|
| Insert    | 520     | 611     | 797     | 708     | 750     | 815     | 1079  | 979  | 2738               |
| Find Hit  | 259     | 251     | 259     | 253     | 334     | 400     | 413   | 517  | 548                |
| Find Miss | 211     | 196     | 218     | 201     | 274     | 263     | 218   | 277  | 673                |
| Erase     | 326     | 449     | 433     | 607     | 771     | 461     | 788   | 960  | 3417               |
| Iterate   | 59      | 29      | 27      | 8.1     | 6.2     | 22      | 40    | 42   | 508                |

### High Load Factor (LF=0.999, 1M buckets, ms)

| Implementation | Insert | Find Hit | Find Miss | Iterate | Erase+Insert |
|----------------|--------|----------|-----------|---------|--------------|
| emhash7        | 150    | 56       | 63        | 3.7     | 245          |
| emhash6        | 152    | 58       | 53        | 5.4     | 235          |
| emhash5        | 200    | 61       | 51        | 3.4     | 1163         |
| emhash8        | 203    | 55       | 43        | 1.9     | 698          |

> `max_load_factor(0.999f)` plus `reserve(1 << 20)` keeps the table at 99.9%
> occupancy. Probe chains dominate at this density, so these numbers are several
> times slower than the default 0.8 load factor — see
> [performance.md](performance.md#excellent-performance-at-high-load-factors)
> for the runnable snippet.

## Optimization Checkpoints (Paired A/B)

The rows below are **relative** paired-A/B deltas (same binary layout, alternating
runs, median of 7 rounds), not absolute ms measurements, so they are not
comparable with the baseline tables above. Details, environment and rejected
directions are in
[notes/2026-12-19](notes/2026-12-19-optimization-history-emhash7-iterator-emhash9-home.md).

| Date | Commit | Change | Measured effect | Trade-off / note |
|------|--------|--------|-----------------|------------------|
| 2026-12-19 | `bf47af68` | `emhash7` iterator: branch hints, `_from >> 3` address math, clang-only eager `begin()/cbegin()` init | clang: all 6 cases improved, `IterateIntegers` min +14.8% / median +20.8%, 6-case geomean ~+3.1% | clang-only path; gcc kept the lazy-init codegen to avoid regressions |
| 2026-12-19 | `64114c0d` | `emhash9` `home_of`: `(low32(hash) ^ high32(hash)) & mask` | consecutive integer keys n=500K: churn -23%, hit -44%, bump -61% (gcc + clang) | small tables (1K/32K) +5%..+18%; random key pools within ±10% noise |

## How to Run Benchmarks Locally

```bash
# Quick comparison (emhash7 / emhash8 / std::unordered_map)
cd bench
g++ -O3 -march=native -std=c++17 -I../include quick_bench.cpp -o quick_bench
./quick_bench 10000000

# Full multi-implementation benchmark (Markdown table output)
g++ -O3 -march=native -DNDEBUG -DABSL_HMAP=1 -std=c++17 \
    -I../include -I../thirdparty comprehensive_bench.cpp -o comprehensive_bench
./comprehensive_bench --n=1000000 --iter=3 --format=md

# High load factor: build the snippet from docs/performance.md with
# -I../include and the same optimization flags

# UDM-style multi-map comparison (build / find / churn / iterate / memory)
cmake -B build -DWITH_BENCHMARKS=ON
cmake --build build --target udm_bench
./build/udm_bench --base 1000000 --rounds 3 --csv /tmp/maps.csv

# Paired A/B single-map harness (see bench/framework/README.md)
./bench/framework/build_single.sh --maps emhash9,emhash7 --ops find_hit,iterate
./bench/framework/ab.sh <binA> <binB> find_hit emhash9 int64 100000
```

## Recording New Results

When adding a benchmark result row, please:

1. Note the commit SHA at the top
2. Include the test environment (CPU, OS, compiler version, build flags)
3. Run each benchmark at least 3 times and report the median
4. If a result regresses by more than 10%, investigate and document the cause
5. If a result improves by more than 20%, document the optimization in the commit message

## Regression Policy

| Change Range | Action |
|--------------|--------|
| ±5%          | No action — within noise |
| 5-10%        | Investigate, document in PR |
| > 10%        | Block PR, require optimization or justification |
