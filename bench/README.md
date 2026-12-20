# Benchmark Directory

## Structure

```
bench/
├── *.cpp           # Official benchmarks (built by CMake WITH_BENCHMARKS=ON)
├── framework/      # Reproducible harness + paired A/B comparison tool (see framework/README.md)
├── udm_ab/         # UDM-style churn/lookup workloads + emhash9 A/B runner (see udm_ab/README.md)
└── README.md       # This file
```

The repository root [CMakeLists.txt](../CMakeLists.txt) is the only build entry
for the official benchmarks. `bench/CMakeLists.txt` is a standalone single-target
project kept for Visual Studio users (`mbench`); do not add new targets there.

## Official Benchmarks (CMake targets)

Built from the repository root with `cmake -B build -DWITH_BENCHMARKS=ON`
(use `-DWITH_EXAMPLES=OFF -DWITH_TESTS=OFF` for a benchmark-only build). The
separate Google Benchmark regression harness under `tests/` is enabled there
with `-DEMHASH_ENABLE_BENCH=ON`; the two switches are independent.

| Target        | Source                     | Description                          |
|---------------|----------------------------|--------------------------------------|
| `ebench`      | ebench.cpp                 | emhash vs third-party (int keys)    |
| `sbench`      | sbench.cpp                 | emhash hash_set benchmarks           |
| `mbench`      | martin_bench.cpp           | Martin's third-party comparison     |
| `cbench`      | comprehensive_bench.cpp    | Comprehensive multi-scenario        |
| `bs`          | bstring.cpp                | String key benchmarks                |
| `bi`          | buint64.cpp                | uint64 key benchmarks                |
| `udm_bench`   | multi_map_bench.cpp       | Multi-map build/find/churn/iterate/memory comparison |
| `jbench`      | hash_join2.cpp             | Hash join (OpenMP when available; serial fallback) |

The `bench/framework/` subdirectory additionally provides `emhash_bench` — a
zero-dependency, reproducible single-workload harness with a paired A/B runner
(`ab.sh` / `ab.ps1`). See [framework/README.md](framework/README.md) for build
and methodology details.

### Multi-map README-style comparison (`udm_bench`)

`multi_map_bench.cpp` follows UDM's README benchmark shape: **build, find
(50% hit), fixed-size churn, iterate and memory** for `uint64_t` and string
keys. It includes `std`, UDM, `boost::unordered_flat_map` when available,
emhash5-9 and emilib1-4, each with its own default hash.

The runner starts one child process per map/round so code layout and allocator
state are not shared. Timed workloads measure five sizes across one octave and
report their geometric mean in ns/op; `memory` reports an approximate peak-RSS
delta in bytes/entry at the largest size (Unix only, Windows prints 0). These
are local comparison numbers, not a reproduction of UDM's published charts:
key length, RNG, operation mix and memory accounting differ.

```bash
cmake --build build --target udm_bench
./build/udm_bench --list-maps
./build/udm_bench --base 1000000 --rounds 3 --csv /tmp/maps.csv
./build/udm_bench --maps udm,emhash8,emhash9 --keys u64,str \
                  --workloads build,find,churn,iterate
```

Use a smaller `--base` / `--ops` for smoke runs. For meaningful ratios, pin the
process to one quiet core, use a fixed compiler and repeat rounds; do not
compare CSV rows measured on different machines or days.

### UDM A/B helpers (`bench/udm_ab/`)

`bench/udm_ab/` mixes a local emhash9 A/B harness with reference copies of
upstream UDM scripts. See [udm_ab/README.md](udm_ab/README.md) for which files
run standalone here (`emhash9_bench.cpp`, `udm_workloads.hpp`,
`run_emhash9_bench.sh`) and which ones expect an external UDM checkout with its
own `scripts/ab/` tree and optional dependencies.

## mbench (`martin_bench.cpp`)

15 workload cases modeled on Martin Ankerl's unordered_map benchmark. Cases and
maps are registered in two tables at the top of `martin_bench.cpp`
(`MB_MAP_LIST` and `g_cases`); the dispatcher instantiates every enabled
`bench_x<Map>` once, so adding a table is one X-macro line and adding a case is
one wrapper plus one `run_case` entry.

```bash
./mbench                      # all cases
./mbench -b6e8                # cases 6..8 (insert / insert-erase / distinct)
./mbench --iter=3             # repeat the suite 3x, report best/median/stddev
./mbench --lf=8               # max_load_factor 0.8 (tenths)
./mbench -56x1                # also enable emhash5/6, emilib1, emilib1m
./mbench --maps=emhash9,boost # only these registry ids
./mbench --list-maps          # print ids, default state and compile state
make mb ONE=emhash9           # single-map binary (or -DMB_ONE_MAP=emhash9)
```

| Option | Meaning |
|---|---|
| `-b<n>e<m>` | run cases n..m (1-15; the list is printed at startup) |
| `--maps=a,b` | run only these registry ids (replaces the default set) |
| `--list-maps` | print registry ids and whether each is enabled/compiled |
| `--iter=N` | repeat the suite N times and aggregate |
| `--warmup=N` | warm-up iterations before timing |
| `--lf=N` | max load factor N/10 |
| `--no-reserve` | skip the `reserve()` variants |
| `--format=csv\|json` | format of the results file |
| `--output=FILE` | results file (default `mbench_results.csv`; empty disables it) |
| `--output-dir=DIR` | additionally append one CSV per case: `DIR/<NN>_<case>.csv` |

`MB_ONE_MAP=<id|index>` (Makefile `ONE=`, CMake `-DMB_ONE_MAP=...`) discards
all other maps at compile time via `if constexpr`, so their benchmark templates
are never instantiated. This cuts compile/LTO time and binary size for
one-map-per-run A/B comparisons; the index is the `--list-maps` row number.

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

## Scratch sources

The remaining top-level sources in `bench/` (`fbench.cpp`, `hbench.cpp`,
`zhash_bench.cc`, `anomaly9.cpp`, `simple_bench.cpp`, …) are one-off
investigations that are not registered in any CMake target. They are kept for
reference and build manually:

```bash
g++ -O3 -std=c++20 -DHAVE_BOOST=1 -DABSL_HMAP=1 -DEMH_PSL=16 \
    -I../include -I../thirdparty bench/<script>.cpp -o /tmp/bench
```

## CI Benchmark Gate

The CI `benchmark` job uses `tests/bench/emhash_bench.cpp` (Google Benchmark),
which covers Insert/FindHit/FindMiss/Erase/Iterate for all 9 maps,
insert/find-hit/find-miss for all 6 sets, and string-key lookup for
emhash7/8/9 at 100K elements. Nightly runs 3 repetitions, stores build metadata
(commit/compiler/CPU), and compares median times against the previous baseline:
a benchmark is reported only when the ratio is at least 1.20x and the absolute
change exceeds 5%. Results remain advisory because shared runners are noisy.

Compare two result files locally with:

```bash
python3 scripts/compare_benchmark.py baseline.json current.json
```
