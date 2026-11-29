#!/bin/bash
# Count conditional jumps (jcc) inside each audit find-function block.
# usage: branch_audit.sh <binary>
BIN=${1:-/tmp/audit_clang2}
objdump -d --demangle "$BIN" | awk '
    /^[0-9a-f]+ <.*a[12]_/ {
        if (name != "") print name "\tjcc=" jcc "\tinsns=" total
        line = $0
        sub(/^[0-9a-f]+ </, "", line)
        sub(/>:.*/, "", line)
        sub(/\(.*$/, "", line)
        name = line; jcc = 0; total = 0
        next
    }
    /^[0-9a-f]+ </ { if (name != "") { print name "\tjcc=" jcc "\tinsns=" total; name = "" } next }
    name != "" && /^[[:space:]]*[0-9a-f]+:/ {
        total++
        if ($0 ~ /[[:space:]]j[a-z]{1,2}[[:space:]]/) jcc++
    }
    END { if (name != "") print name "\tjcc=" jcc "\tinsns=" total }
' | sort
