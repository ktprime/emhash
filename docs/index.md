# emhash Documentation

Documentation index for the emhash hash table library. The project overview,
feature matrix and quick start live in the [README](../README.md).

## Guides

- [API Reference](api.md)
- [Design Principles](design.md)
- [Performance Overview](performance.md)
- [Performance Tips](performance_tips.md)
- [Usage Notes](usage_notes.md) — thread safety, reference stability, iteration
- [FAQ](faq.md)
- [Migration Guide](migration_guide.md) — moving from `std::unordered_map`
- [Examples](examples/README.md)

## Testing & Benchmarks

- [Test Analysis & Coverage Report](test_analysis.md)
- [Performance Tracking](performance_tracking.md) — benchmark history per version
- [Benchmark framework](../bench/framework/README.md) — reproducible harness + A/B runner

## Architecture Decisions

- [ADR Overview](adr/README.md) — open addressing, header-only, emhash8 split index,
  emhash7 no-tombstones, prefetch, emhash6/7 bitmask layout, emilib4 Swiss-table experiment

## Engineering Notes

Dated analysis notes from optimization sessions (status and topic overview in
[Engineering Notes index](notes/README.md)):

- [2026-07-08 — Map performance optimization](notes/2026-07-08_1030-map-performance-optimization.md)
- [2026-11-23 — CPU-level hash map optimizations](notes/2026-11-23-cpu-level-hash-map-optimizations.md)
- [2026-11-23 — Flat hash map index optimizations](notes/2026-11-23-flat-hash-map-index-optimizations.md)
- [2026-11-28 — emihmap2 churn analysis](notes/2026-11-28-emihmap2-churn-analysis.md)
- [2026-11-28 — lserver issues](notes/2026-11-28-lserver-issues.md)
- [2026-12-19 — emhash7 iterator / emhash9 home optimization history](notes/2026-12-19-optimization-history-emhash7-iterator-emhash9-home.md)
