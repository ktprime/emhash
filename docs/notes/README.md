# Engineering Notes

Dated analysis and optimization notes. They are working records, not API
contracts: later measurements can revise or supersede earlier conclusions.
Check the status column first when using a note as input for new work.

| Date | Note | Status | Topic |
|------|------|--------|-------|
| 2026-07-08 | [Map performance optimization](2026-07-08_1030-map-performance-optimization.md) | Historical reference (upstream `unordered_dense` session) | Handoff from a `bench_quick_overall_udm` optimization pass; methodology and rejected experiments |
| 2026-11-23 | [CPU-level hash map optimizations](2026-11-23-cpu-level-hash-map-optimizations.md) | Reference checklist; early conclusions partly revised by later A/B runs | Instruction/branch/cache/compiler checklist mapped to emhash/emilib |
| 2026-11-23 | [Flat hash map index optimizations](2026-11-23-flat-hash-map-index-optimizations.md) | Reference article summary | Index-structure designs and trade-offs |
| 2026-11-28 | [emihmap2 churn analysis](2026-11-28-emihmap2-churn-analysis.md) | Baseline data | Bucket distribution, probe lengths and churn degradation in `emihmap2` |
| 2026-11-28 | [lserver issues](2026-11-28-lserver-issues.md) | Revised (2026-11-29 banner; further updates inline) | Server-only anomalies vs local dual-compiler results |
| 2026-12-19 | [Optimization history: emhash7 iterator / emhash9 home](2026-12-19-optimization-history-emhash7-iterator-emhash9-home.md) | Current for the 2026-12-19 commits | `bf47af68`, `64114c0d`, rejected directions, tooling and A/B data |

Add new notes to both this table and the MkDocs navigation in
[`docs/mkdocs.yml`](../mkdocs.yml).
