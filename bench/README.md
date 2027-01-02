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

20 workload cases: 17 modeled on Martin Ankerl's unordered_map benchmark plus 3
application-scenario cases (18 `wordFreq` Zipf word counting, 19 `hashJoin`
star-schema build/probe aggregation, 20 `gameAoi` MMO AOI spatial hash grid with
move/erase/3x3 neighbor queries). Cases and
maps are registered in two tables at the top of `martin_bench.cpp`
(`MB_MAP_LIST` and `g_cases`); the dispatcher instantiates every enabled
`bench_x<Map>` once, so adding a table is one X-macro line and adding a case is
one wrapper plus one `run_case` entry.

Workload sizes are controlled by three presets: `--mode=fast` (scale 1/32,
quick smoke), `--mode=normal` (scale 1/8, default), and `--mode=full` (scale 1,
original sizes). A custom factor can be passed with `--scale=0.05` (0, 1].
Case sizes are calibrated against boost flat in normal mode: each top-level
case targets roughly 1 s on boost (staying well inside the 0.3–30 s window,
with full mode still under 30 s); multi-tier sub-tests (the smaller
`randomFind` and `insert` tiers) can individually finish faster; the 0.3 s floor
applies to case aggregates. Case 15 (`udb3`) alternates update segments and
insert/erase segments so both code paths run under the default seed.

```bash
./mbench                      # all cases at normal (1/8) scale
./mbench --mode=fast          # quick smoke run (1/32 sizes)
./mbench --mode=full          # original full-size workload
./mbench --scale=0.05         # custom scale factor (overrides --mode)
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
| `-b<n>e<m>` | run cases n..m (1-20; the list is printed at startup). Adversarial stress cases 12/13 (`InsertEraseContinue` / `InsertEraseBegin`), 16 (`HoleFragmentation`) and 17 (`HashClustered`) are skipped by default and only run when explicitly included via `-b`/`-e` |
| `-i` | toggle the indivi group (`flat_u`/`flat_w`) together |
| `--maps=a,b` | run only these registry ids (replaces the default set) |
| `--list-maps` | print registry ids and whether each is enabled/compiled |
| `--iter=N` | repeat the suite N times and aggregate |
| `--warmup=N` | warm-up iterations before timing |
| `--lf=N` | max load factor: tenths (`8`) or fraction (`0.8`). Ignored by `absl`, `boost` and indivi maps (noted in the config line/HTML; warns on stderr only when `--lf`/`-l` is explicitly passed) |
| `--mode=fast\|normal\|full` | workload scale preset: `fast` = 1/32, `normal` = 1/8 (default), `full` = 1 (original sizes) |
| `--scale=F` | custom workload scale in `(0, 1]`, overrides `--mode` |
| `--no-reserve` | skip the `reserve()` variants |
| `--format=html\|csv\|json\|text` | extra export format (default `html`; `text` = console only) |
| `--output=FILE` | export file (default `mbench_results_<YYYYMMDD_HHMMSS>.<format>`; empty disables it) |
| `--output-dir=DIR` | additionally append one aggregated CSV per case: `DIR/<NN>_<case>.csv` |
| `-h`, `--help` | print usage and exit |

`MB_ONE_MAP=<id|index>` (Makefile `ONE=`, CMake `-DMB_ONE_MAP=...`) discards
all other maps at compile time via `if constexpr`, so their benchmark templates
are never instantiated. This cuts compile/LTO time and binary size for
one-map-per-run A/B comparisons; the index is the `--list-maps` row number.
In single-map builds cross-map `check_consistent` comparisons are inactive
(only built-in absolute `verify` checks apply; cases with per-scale `n` checks
only assert their absolute constants at `--mode=full`), and startup prints a
note saying so.

The aggregated best/median/stddev table is always printed as text. In
addition, every run exports all cases to one timestamped file (so runs do not
overwrite each other): HTML by default
(`mbench_results_<YYYYMMDD_HHMMSS>.html`, a standalone report with one
horizontal bar chart per workload group plus an overall geometric-mean
ranking with each case weighted equally (multi-tier cases are aggregated to
one case-level mean first); adversarial stress cases `InsertEraseBegin` /
`InsertEraseContinue` / `HoleFragmentation` / `HashClustered`
are skipped by default, and when explicitly enabled with `-b`/`-e` are shown
in their own section and excluded from the overall ranking; maps
missing a workload group are listed separately as partial coverage instead of
being ranked against full-coverage maps), or CSV/JSON with `--format=csv|json`,
with columns
`Test,HashMap,Time,Median,StdDev,Operations,Throughput,LoadFactor,MapSize,MemBytes`.
`--format=text` prints only the console text; `--output=FILE` uses an explicit
filename and `--output=` disables the export.
`--output-dir` is the convenient form for charting one workload: the per-case
file only holds that case's aggregated rows (same best/median/stddev columns as
the main file), so pandas/gnuplot/Excel can plot `Time` vs `HashMap` directly.
Appending keeps re-runs in the same file.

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
