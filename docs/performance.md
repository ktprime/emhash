# Performance Overview

## Performance Comparison with Mainstream Implementations (lower is better)

Test environment: AMD Ryzen 7 5800H (16 threads) / WSL2 Ubuntu 22.04 / GCC 16.0.1

Release context: measured during the 1.4.0 benchmark refresh (2026-12-12) and
carried over unchanged for 1.4.1; it was **not** remeasured for 1.4.1 or after
the 2026-12-19 `emhash7`/`emhash9` optimizations. These are single best-of-3
wall-clock numbers without a recorded variance, so use them for rough ranking
only. CPU frequency scaling, allocator, WSL virtualization and key distribution
can change the ordering.

Recent optimizations (`emhash7` clang iterator init, `emhash9` home-group
distribution for consecutive integer keys) are recorded with their paired-A/B
deltas in [notes/2026-12-19](notes/2026-12-19-optimization-history-emhash7-iterator-emhash9-home.md)
and [performance_tracking.md](performance_tracking.md#optimization-checkpoints-paired-ab).

Build flags: `-O3 -march=native -DNDEBUG -std=c++17`

Workload: 10M `uint64_t` keys mapped to `uint64_t` values; each phase runs 10M
operations after a `reserve(N)` insert phase; best of 3 runs. The loops feed a
`volatile` sink so no lookup/iteration is optimized away.

| Operation | emhash5 | emhash6 | emhash7 | emhash8 | emhash9 | emilib2 | phmap | absl | std::unordered_map |
|-----------|---------|---------|---------|---------|---------|---------|-------|------|--------------------|
| Insert (10M) | 520 | 611 | 797 | 708 | 750 | 815 | 1079 | 979 | 2738 |
| Find Hit | 259 | 251 | 259 | 253 | 334 | 400 | 413 | 517 | 548 |
| Find Miss | 211 | 196 | 218 | 201 | 274 | 263 | 218 | 277 | 673 |
| Erase | 326 | 449 | 433 | 607 | 771 | 461 | 788 | 960 | 3417 |
| Iterate | 59 | 29 | 27 | 8.1 | 6.2 | 22 | 40 | 42 | 508 |

All numbers are milliseconds. Absolute timings depend heavily on CPU, compiler,
allocator and key distribution — reproduce on your own hardware before choosing
an implementation.

> **Note**: the dense-pairs layout of emhash8/emhash9 (and the SIMD group layouts
> of emilib2-4) makes full iteration an order of magnitude cheaper than on
> node-based `std::unordered_map`.

## Excellent Performance at High Load Factors

Even at an extreme load factor of **0.999**, emhash maintains usable performance:

```cpp
emhash7::HashMap<int64_t, int> myhash(1 << 20, 0.999f);
// Insert ~1M elements without rehash
// Insert/erase keep working at 99.9% occupancy
```

### How it works

The following is an illustrative excerpt; `getus()`, `srngi()` and `srnge()`
are timing/random helpers from the benchmark sources, so it is not a standalone
source file. For a runnable high-load stress test, build and run
`tests/stress/test_highload.cpp`; the multi-version benchmark is the `cbench`
target described in [bench/README.md](../bench/README.md).

```cpp
// Illustrative core loop — not a standalone translation unit.
static void RunHighLoadFactor()
{
    const auto max_lf = 0.999f; // <= 0.999f
    const auto vsize  = 1u << 20; // must be a power of two

    emhash7::HashMap<int64_t, int> myhash;
    myhash.max_load_factor(max_lf);
    myhash.reserve(vsize); // bucket_count stays a power of two

    const auto n = size_t(myhash.bucket_count() * max_lf);
    auto nowus = getus();
    for (size_t i = 0; i < n; i++)
        myhash.emplace(srngi(), (int)i);
    const auto insert_time = getus() - nowus; nowus = getus();

    // erase & insert at a fixed load factor
    for (size_t i = 0; i < n / 2; i++) {
        myhash.erase(srnge()); // erase an old key
        myhash[srngi()] = 1;   // insert a new key
    }
    const auto erase_time = getus() - nowus;
    printf("vsize = %d, load factor = %.4f, insert/erase = %ld/%ld ms\n",
        vsize, myhash.load_factor(), insert_time / 1000, erase_time / 1000);
}
```

Full benchmark code with multi-version comparison: [bench/comprehensive_bench.cpp](https://github.com/ktprime/emhash/blob/master/bench/comprehensive_bench.cpp)

For a zero-dependency local sanity check covering emhash7, emhash8 and
`std::unordered_map` at 10M keys:

```bash
g++ -O3 -march=native -std=c++17 -Iinclude bench/quick_bench.cpp -o /tmp/quick_bench
/tmp/quick_bench 10000000
```

That harness uses a different random/find-miss sequence from the table above;
it is a sanity check, not a bit-for-bit reproduction of the historical run.

### Real benchmark results (1M buckets, LF=0.999)

Test environment: AMD Ryzen 7 5800H / WSL2 Ubuntu 22.04 / GCC 16.0.1, `-O3 -march=native -DNDEBUG` (1.4.0 measurement; no variance recorded).

| hashmap | Insert(ms) | Find Hit(ms) | Find Miss(ms) | Iterate(ms) | Erase+Insert(ms) | LF% |
|---------|------------|--------------|---------------|-------------|------------------|-----|
| emhash7::HashMap | 150 | 56 | 63 | 3.7 | 245 | 99.9 |
| emhash6::HashMap | 152 | 58 | 53 | 5.4 | 235 | 99.9 |
| emhash5::HashMap | 200 | 61 | 51 | 3.4 | 1163 | 99.9 |
| emhash8::HashMap | 203 | 55 | 43 | 1.9 | 698 | 99.9 |

> At 99.9% occupancy every lookup walks long probe chains, so absolute timings
> are several times worse than the 0.8–0.9 range. emhash5 and emhash8 pay the
> most for erase+insert churn at this density; prefer emhash7 or emhash6 if you
> really need to operate at 0.999.
>
> Other hash maps (absl, phmap, ska, tsl, robin_hood) cannot run at 0.999 LF —
> they either cap `max_load_factor` at ~0.875 or suffer catastrophic clustering.
