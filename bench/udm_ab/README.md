# bench/udm_ab

Two kinds of files live here; only the first group is maintained for this repository.

## Local emhash9 A/B harness

| File | Purpose |
|------|---------|
| `emhash9_bench.cpp` | Self-contained single-header benchmark for `emhash9` (`build`, `build_reserved`, `churn`, `hit`, `miss`, `half`, `bump`) |
| `udm_workloads.hpp` | UDM-style workload helpers used by `emhash9_bench.cpp` |
| `run_emhash9_bench.sh` | Paired A/B runner: builds `HEAD` vs working-tree `hash_table9.hpp` and alternates rounds |

Build and smoke it from the repository root:

```bash
g++ -std=c++20 -O2 -DNDEBUG -Iinclude bench/udm_ab/emhash9_bench.cpp -o /tmp/emhash9_udm_bench
/tmp/emhash9_udm_bench --contig SMOKE hit 2000 1
```

CI (`bench-compile`) runs the same two commands. For a full paired comparison on
`emhash9` home distribution use `./run_emhash9_bench.sh [compiler] [rounds] [--contig]`
(see the script header for arguments; it creates `build_emhash9_ab/`).

## Upstream UDM reference copies

The remaining scripts (`run.sh`, `solo.sh`, `maps.sh`, `bench_readme.sh`,
`quiet.sh`, `maps.cpp`, `maps.h`, `bench_readme.cpp`) are copied from the
upstream UDM `scripts/ab/` tree for reference. They are **not** wired into this
repository's build or CI: they expect UDM's own layout and optional third-party
checkouts (`NANOBENCH_INCLUDE`, `ABSL_ROOT`, `FOLLY_ROOT`, `INDIVI_INCLUDE`,
`VERSTABLE_INCLUDE`, `IHTAB_INCLUDE`, ...). Do not run them from here without
adapting the paths; `emhash9_bench.cpp` + `run_emhash9_bench.sh` are the
supported local entry points.
