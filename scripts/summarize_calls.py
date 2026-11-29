#!/usr/bin/env python3
# Summarize audit_calls.sh output: op -> set of called member names, per compiler.
import re
import sys

def summarize(path):
    cur_op, cur_map = None, None
    res = {}
    order = []
    for line in open(path):
        if line.startswith("== "):
            body = line[3:]
            op = re.search(r"(a\d_\w+)", body)
            mp = re.search(r"(emhash\d|emilib\d?m?|emilib1m|ankerl)", body)
            cur_op = op.group(1) if op else body.strip()[:20]
            cur_map = mp.group(1) if mp else "?"
            key = (cur_map, cur_op)
            if key not in res:
                res[key] = set()
                order.append(key)
        else:
            m = re.search(r"<(.*)>\s*$", line.strip())
            if not m:
                continue
            sym = m.group(1)
            names = re.findall(r"::([A-Za-z_~]\w*)\(", sym)
            name = names[-1] if names else sym.split("(")[0]
            ns = re.search(r"(emhash\d|emilib\d?|emilib1m|ankerl)", sym)
            res[(cur_map, cur_op)].add((ns.group(1) if ns else "?") + "::" + name)
    return res, order

clang, _ = summarize("/tmp/calls_clang2.txt")
gcc, _ = summarize("/tmp/calls_gcc2.txt")

maps = sorted(set(k[0] for k in clang) | set(k[0] for k in gcc))
ops = ["a1_find_hit", "a2_find_miss", "a3_insert_new", "a4_update", "a5_erase_key", "a6_iterate", "a7_erase_begin"]

for mp in maps:
    print(f"\n===== {mp} =====")
    for op in ops:
        c = clang.get((mp, op), set())
        g = gcc.get((mp, op), set())
        only_c = c - g
        only_g = g - c
        if only_c or only_g:
            print(f"  {op}:")
            if only_c:
                print(f"    clang-only : {sorted(only_c)}")
            if only_g:
                print(f"    gcc-only   : {sorted(only_g)}")
        else:
            print(f"  {op}: same ({sorted(c) if c else 'no calls'})")
