#!/usr/bin/env bash
# Regression gate for the no-exception contract:
#   1. no try/catch/throw/abort in public headers;
#   2. all public headers compile (and instantiate) with -fno-exceptions.
# Usage: bash scripts/check_no_exceptions.sh [compiler]
set -u
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
CXX="${1:-g++}"

# 1. Source scan: the containers must not throw, catch or abort().
hits=$(grep -RInE '\b(try|catch|throw)\b|std::abort\(|std::bad_alloc|out_of_range|length_error' \
    "$ROOT_DIR/include" --include='*.hpp' --include='*.h' | grep -v 'no exception\|EMH_CRASH\|instead of throwing\|does not throw\|never throws\|not throw' || true)
if [ -n "$hits" ]; then
    echo "FAIL: exception/abort usage found in public headers:"
    echo "$hits"
    exit 1
fi
echo "OK: no try/catch/throw/abort in include/"

# 2. Compile + link the probe TU with exceptions disabled.
probe="$ROOT_DIR/scripts/no_exceptions_probe.cpp"
if "$CXX" -std=c++17 -fno-exceptions -O1 -I"$ROOT_DIR/include" "$probe" -o /tmp/no_exceptions_probe 2>/tmp/no_exceptions_probe_err.txt; then
    echo "OK: probe compiled with -fno-exceptions ($CXX)"
else
    echo "FAIL: -fno-exceptions compile failed ($CXX):"
    tail -30 /tmp/no_exceptions_probe_err.txt
    exit 1
fi
