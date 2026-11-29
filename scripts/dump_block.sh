#!/bin/bash
# Dump instruction mnemonics of an audit function block and diff two binaries.
# usage: dump_block.sh <bin1> <bin2> <match_substring>
M="$3"
for i in 1 2; do
    bin=${!i}
    objdump -d --demangle "$bin" | awk -v pat="$M" '
        $0 ~ "^[0-9a-f]+ <.*" pat {f=1}
        f && /^[0-9a-f]+ </ && $0 !~ pat {exit}
        f {print $3}
    ' > "/tmp/blk_$i.txt"
done
diff /tmp/blk_1.txt /tmp/blk_2.txt
echo "DIFF_LINES=$(diff /tmp/blk_1.txt /tmp/blk_2.txt | wc -l)"
