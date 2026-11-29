#!/bin/bash
# Interleaved A/B: run old/new audit binaries alternately, keep per-op minimum.
for r in 1 2 3; do
    for tag in old new; do
        [ "$tag" = old ] && bin=/tmp/audit_clang2 || bin=/tmp/audit_cmov_clang
        "$bin" > "/tmp/ab_${tag}_$r.txt" 2>&1
    done
done
echo RUNS_DONE
