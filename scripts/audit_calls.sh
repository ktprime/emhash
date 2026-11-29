#!/bin/bash
# Per-audit-function call-target extraction from a binary.
# usage: audit_calls.sh <binary>
BIN=${1:?binary required}
objdump -d --demangle "$BIN" | awk '
    /^[0-9a-f]+ <.*a[1-7]_/ {
        inb = 1
        line = $0
        sub(/^[0-9a-f]+ </, "", line)
        sub(/>:.*/, "", line)
        # shorten: keep the audit op name and the map namespace
        printf "\n== %s\n", line
        next
    }
    /^[0-9a-f]+ </ { inb = 0; next }
    inb && /call/ { print "   " $0 }
' | grep -v '@plt\|steady_clock\|printf\|operator new\|operator delete\|memset'
