# Benchmark Directory

## Structure

```
bench/
├── *.cpp           # Official benchmarks (built by CMake WITH_BENCHMARKS=ON)
├── framework/      # Reproducible harness + paired A/B comparison tool (see framework/README.md)
├── research/       # One-off investigation scripts (not built by CMake)
└── README.md       # This file
```

## Official Benchmarks (CMake targets)

Built via `cmake -B build -DWITH_BENCHMARKS=ON`:

| Target        | Source                     | Description                          |
|---------------|----------------------------|--------------------------------------|
| `ebench`      | ebench.cpp                 | emhash vs third-party (int keys)    |
| `sbench`      | sbench.cpp                 | emhash hash_set benchmarks           |
| `mbench`      | martin_bench.cpp           | Martin's third-party comparison     |
| `cbench`      | comprehensive_bench.cpp    | Comprehensive multi-scenario        |
| `bs`          | bstring.cpp                | String key benchmarks                |
| `bi`          | buint64.cpp                | uint64 key benchmarks                |
| `fbench`      | fbench.cpp                 | Find-focused benchmarks              |
| `hbench`      | hbench.cpp                 | Hash function comparison             |
| `zbench`      | zhash_bench.cc             | zhashmap comparison                  |
| `jbench`      | hash_join2.cpp             | Hash join (OpenMP parallel)          |

The `bench/framework/` subdirectory additionally provides `emhash_bench` — a
zero-dependency, reproducible single-workload harness with a paired A/B runner
(`ab.sh` / `ab.ps1`). See [framework/README.md](framework/README.md) for build
and methodology details.

## mbench (`martin_bench.cpp`)

15 workload cases modeled on Martin Ankerl's unordered_map benchmark. Each case
function takes the hash map type as a template parameter, so adding a table means
adding one `{ bench_x<Map>(); }` call.

```bash
./mbench                      # all cases
./mbench -b6e8                # cases 6..8 (insert / insert-erase / distinct)
./mbench --iter=3             # repeat the suite 3x, report best/median/stddev
./mbench --lf=8               # max_load_factor 0.8 (tenths)
./mbench -56x1                # also enable emhash5/6, emilib1, emilib1m
```

| Option | Meaning |
|---|---|
| `-b<n>e<m>` | run cases n..m (1-15; the list is printed at startup) |
| `--iter=N` | repeat the suite N times and aggregate |
| `--warmup=N` | warm-up iterations before timing |
| `--lf=N` | max load factor N/10 |
| `--no-reserve` | skip the `reserve()` variants |
| `--format=csv\|json` | format of the results file |
| `--output=FILE` | results file (default `mbench_results.csv`; empty disables it) |
| `--output-dir=DIR` | additionally append one CSV per case: `DIR/<NN>_<case>.csv` |

Every run writes all cases to `mbench_results.csv` (CSV in the default text
mode, JSON with `--format=json`), with columns
`Test,HashMap,Time,Median,StdDev,Operations,Throughput,LoadFactor,MapSize,MemBytes`.
`--output-dir` is the convenient form for charting one workload: the per-case
file only holds that case's rows, so pandas/gnuplot/Excel can plot `Time` vs
`HashMap` directly. Rows are appended, which keeps `--iter` repetitions and
re-runs in the same file.

### Windows build

MSVC needs `/utf-8`: `util.h` contains UTF-8 comments that the default code page
mis-parses (spurious `C1020: unexpected #endif`). `/arch:AVX2` keeps a single
binary usable on Haswell-and-later CPUs, `/MT` drops the VC++ redistributable
dependency.

```bat
call "...\VC\Auxiliary\Build\vcvars64.bat"
cl /std:c++20 /O2 /DNDEBUG /DNOMINMAX /EHsc /MT /arch:AVX2 /utf-8 ^
   /I..\include /I..\thirdparty martin_bench.cpp /Fe:mbench_win64.exe
```

`clang-cl` accepts the same flags. For Visual Studio, `bench/CMakeLists.txt`
generates a single-project solution:

```powershell
cmake -S bench -B bench/vsbuild -G "Visual Studio 17 2022" -A x64
cmake --build bench/vsbuild --config Release --target mbench
```

## Research Scripts (bench/research/)

One-off investigation scripts not included in the CMake build:
- `bench_swiss_debug*.cpp` — Swiss table debugging
- `bench_diag*.cpp`, `bench_hash_diag.cpp`, `bench_clang_diag.cpp` — Diagnostic benchmarks
- `find_asm_micro.cpp`, `find_clang_investigate.cpp` — Assembly-level find analysis
- `find_prefetch_test.cpp` — Prefetch impact measurement
- `microbench_emihmap4.cpp`, `micro_udm.cpp` — Micro-benchmarks for single implementations

To compile a research script manually:

```bash
g++ -O3 -std=c++17 -I../include -I../thirdparty research/<script>.cpp -o /tmp/bench
```

## CI Benchmark Gate

The CI `benchmark` job uses `tests/bench/emhash_bench.cpp` (Google Benchmark),
which covers Insert/FindHit/FindMiss/Erase/Iterate for all emhash map and set
types at 100K elements, plus string key and SetFindMiss scenarios.
Regression threshold: **20%** (see `.github/workflows/ci.yml`).
