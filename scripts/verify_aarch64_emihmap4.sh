#!/usr/bin/env bash
# Cross-compile verification for include/emilib/emihmap4.hpp on aarch64.
#
# Two toolchain modes, picked automatically:
#
#   native-cross  aarch64-linux-gnu-g++ (or $CXX_AARCH64) is installed.
#                 Full compile + link, and a runtime sanity test under
#                 qemu-aarch64 when qemu is available.
#
#   clang-sysroot no aarch64 toolchain. clang++ --target=aarch64-linux-gnu is
#                 combined with the host libstdc++ headers plus a corrected
#                 bits/wordsize.h overlay. Compile-only (no link).
#
# The overlay is required: the host glibc wordsize.h only recognises
# __x86_64__, so without it __WORDSIZE collapses to 32, uintptr_t becomes
# 32-bit and emihmap4's pointer masking fails with "cast from pointer to
# smaller type". That diagnostic is a sysroot artifact, not a code bug.
#
# Usage:
#   scripts/verify_aarch64_emihmap4.sh [-s|--strict] [-v|--verbose]
#
#   -s  treat warnings as errors (-Werror)
#   -v  echo the full compiler commands

set -uo pipefail

STRICT=0
VERBOSE=0
for arg in "$@"; do
    case "$arg" in
        -s | --strict) STRICT=1 ;;
        -v | --verbose) VERBOSE=1 ;;
        -h | --help)
            sed -n '2,/^$/{/^$/d;p}' "$0"
            exit 0
            ;;
        *)
            echo "unknown option: $arg" >&2
            exit 2
            ;;
    esac
done

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
INC="$ROOT/include"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

CHECKS=0
FAILED=0
SKIPPED=0

pass() { CHECKS=$((CHECKS + 1)); printf '  [ ok ] %s\n' "$1"; }
fail() {
    CHECKS=$((CHECKS + 1))
    FAILED=$((FAILED + 1))
    printf '  [FAIL] %s\n' "$1"
    [ $# -gt 1 ] && printf '%s\n' "$2" | sed 's/^/         /'
}
skip() { SKIPPED=$((SKIPPED + 1)); printf '  [skip] %s\n' "$1"; }

run() {
    if [ "$VERBOSE" -eq 1 ]; then
        printf '         $ %s\n' "$*" >&2
    fi
    "$@"
}

# ---------------------------------------------------------------- test sources
# A TU that instantiates HashMap and exercises insert/find/erase/iterate, so the
# whole template (not just the header parse) has to compile.
write_runtime_tu() {
    cat >"$1" <<'EOF'
#include <cstdint>
#include <cstdio>
#include "emilib/emihmap4.hpp"

int main() {
    emilib4::HashMap<uint64_t, uint64_t> m;
    constexpr uint64_t n = 20000;
    for (uint64_t i = 0; i < n; ++i)
        m.insert_or_assign(i * 2654435761u, i);

    uint64_t sum = 0;
    for (uint64_t i = 0; i < n; ++i) {
        auto it = m.find(i * 2654435761u);
        if (it != m.end())
            sum += it->second;
    }
    for (uint64_t i = 0; i < n; i += 2)
        m.erase(i * 2654435761u);

    uint64_t iter = 0;
    for (auto it = m.begin(); it != m.end(); ++it)
        iter += it->second;

    const bool ok = m.size() == n / 2 && sum == n * (n - 1) / 2;
    std::printf("size=%zu expect=%llu sum=%llu iter=%llu %s\n", m.size(),
                (unsigned long long)(n / 2), (unsigned long long)sum,
                (unsigned long long)iter, ok ? "OK" : "MISMATCH");
    return ok ? 0 : 1;
}
EOF
}

# Compile-only TU: heavier key types plus the ARM prefetch macro enabled.
write_compile_tu() {
    cat >"$1" <<'EOF'
#include <cstdint>
#include <string>
#include "emilib/emihmap4.hpp"

template <typename K> struct key_maker {
    static K make(int i) { return static_cast<K>(i); }
};
template <> struct key_maker<std::string> {
    static std::string make(int i) { return std::to_string(i); }
};

template <typename K> static void exercise() {
    emilib4::HashMap<K, int> m;
    for (int i = 0; i < 5000; ++i)
        m.insert_or_assign(key_maker<K>::make(i), i);
    for (int i = 0; i < 5000; i += 3)
        m.erase(key_maker<K>::make(i));
    (void)m.find(key_maker<K>::make(7));
    (void)m.size();
    (void)m.begin();
}

void instantiate_all() {
    exercise<int>();
    exercise<uint32_t>();
    exercise<uint64_t>();
    exercise<std::string>();
}
EOF
}

# Reports which fingerprint path the target selects.
write_path_probe() {
    cat >"$1" <<'EOF'
#include <cstdio>
#include "emilib/emihmap4.hpp"

int main() {
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    std::puts("fingerprint path: SSE2/NEON vector");
#else
    std::puts("fingerprint path: scalar fallback");
#endif
    return 0;
}
EOF
}

write_ptr_probe() {
    cat >"$1" <<'EOF'
#include <stdint.h>
static_assert(sizeof(uintptr_t) == 8, "aarch64 uintptr_t must be 64-bit");
static_assert(sizeof(void *) == 8, "aarch64 pointer must be 64-bit");
int main() { return 0; }
EOF
}

write_runtime_tu "$WORK/runtime.cpp"
write_compile_tu "$WORK/compile.cpp"
write_path_probe "$WORK/path.cpp"
write_ptr_probe "$WORK/ptr.cpp"

# ------------------------------------------------------------- toolchain setup
MODE=""
CXX=""
CXXFLAGS=(-std=c++17 -O2 -I"$INC")

if [ -n "${CXX_AARCH64:-}" ]; then
    CXX="$CXX_AARCH64"
    MODE="native-cross"
else
    for cand in aarch64-linux-gnu-g++ aarch64-linux-gnu-g++-14 aarch64-linux-gnu-g++-13 aarch64-linux-gnu-g++-12; do
        if command -v "$cand" >/dev/null 2>&1; then
            CXX="$cand"
            MODE="native-cross"
            break
        fi
    done
fi

if [ -z "$MODE" ]; then
    for cand in clang++ clang++-21 clang++-20 clang++-19 clang++-18 clang++-17; do
        if command -v "$cand" >/dev/null 2>&1 &&
            echo 'int main(){return 0;}' | "$cand" --target=aarch64-linux-gnu -x c++ -fsyntax-only - >/dev/null 2>&1; then
            CXX="$cand"
            MODE="clang-sysroot"
            break
        fi
    done
fi

if [ -z "$MODE" ]; then
    echo "error: no aarch64-capable compiler found" >&2
    echo "       install g++-aarch64-linux-gnu, or set CXX_AARCH64 / use clang++" >&2
    exit 2
fi

if [ "$MODE" = "clang-sysroot" ]; then
    RES=$("$CXX" -print-resource-dir 2>/dev/null)
    CXXINC=$(ls -d /usr/include/c++/[0-9]* 2>/dev/null | sort -V | tail -1)
    if [ -z "$RES" ] || [ -z "$CXXINC" ]; then
        echo "error: cannot locate clang resource dir or host libstdc++ headers" >&2
        exit 2
    fi

    # The multiarch dir (e.g. x86_64-linux-gnu) holds bits/c++config.h. clang's
    # -dumpmachine may differ from the distro's dir name, so locate it by path.
    CXXVER=$(basename "$CXXINC")
    CXXCFG=$(ls -d /usr/include/*/c++/"$CXXVER"/bits 2>/dev/null | head -1)
    if [ -n "$CXXCFG" ]; then
        MULTIARCH=$(basename "$(dirname "$(dirname "$(dirname "$CXXCFG")")")")
    else
        MULTIARCH=$("$CXX" -dumpmachine 2>/dev/null)
    fi
    if [ -z "$MULTIARCH" ]; then
        echo "error: cannot locate the multiarch include dir" >&2
        exit 2
    fi

    # aarch64 glibc wordsize.h: the host copy only knows __x86_64__.
    mkdir -p "$WORK/overlay/bits"
    cat >"$WORK/overlay/bits/wordsize.h" <<'EOF'
/* aarch64 glibc wordsize (stands in for the host x86_64 copy) */
#if defined __aarch64__ && !defined __ILP32__
# define __WORDSIZE 64
#else
# define __WORDSIZE 32
#endif
EOF

    CXXFLAGS+=(
        --target=aarch64-linux-gnu
        -stdlib=libstdc++
        -nostdinc
        -isystem "$WORK/overlay"
        -isystem "$RES/include"
        -isystem "$CXXINC"
        -isystem "/usr/include/$MULTIARCH/c++/$CXXVER"
        -isystem /usr/include
        -isystem "/usr/include/$MULTIARCH"
    )
fi

if [ "$STRICT" -eq 1 ]; then
    # -stdlib=libstdc++ is a driver argument; clang reports it as "unused" when
    # -nostdinc bypasses its effect, which -Werror would turn into an error.
    CXXFLAGS+=(-Wall -Wextra -Werror -Wno-unused-command-line-argument)
else
    CXXFLAGS+=(-w)
fi

printf 'repo    : %s\n' "$ROOT"
printf 'mode    : %s\n' "$MODE"
printf 'compiler: %s\n' "$("$CXX" --version 2>/dev/null | head -1)"
printf 'target  : aarch64\n\n'

# ------------------------------------------------------------------- 1. width
echo "1) target data model"
if rm -f "$WORK/ptr.o" && run "$CXX" "${CXXFLAGS[@]}" -ffreestanding -c "$WORK/ptr.cpp" -o "$WORK/ptr.o" 2>"$WORK/ptr.err"; then
    pass "uintptr_t and void* are 64-bit on the target"
else
    fail "uintptr_t/void* width check" "$(cat "$WORK/ptr.err")"
fi

# --------------------------------------------------------- 2. header compiles
echo "2) header parse"
if run "$CXX" "${CXXFLAGS[@]}" -fsyntax-only "$WORK/compile.cpp" 2>"$WORK/hdr.err"; then
    pass "emihmap4.hpp parses for aarch64"
else
    fail "emihmap4.hpp parse" "$(head -20 "$WORK/hdr.err")"
fi

# ------------------------------------------- 3. template instantiation objects
echo "3) template instantiation"
if run "$CXX" "${CXXFLAGS[@]}" -c "$WORK/compile.cpp" -o "$WORK/compile.o" 2>"$WORK/obj.err"; then
    pass "HashMap<int|uint32|uint64|string> instantiate and emit an object"
    if command -v file >/dev/null 2>&1 && command -v readelf >/dev/null 2>&1; then
        ARCH=$(readelf -h "$WORK/compile.o" 2>/dev/null | awk -F: '/Machine/ {gsub(/^ +/, "", $2); print $2}')
        case "$ARCH" in
            *AArch64* | *ARM*) pass "object machine is $ARCH" ;;
            *) fail "unexpected object machine: ${ARCH:-<none>}" ;;
        esac
    else
        skip "object machine check (readelf/file unavailable)"
    fi
else
    fail "template instantiation" "$(head -20 "$WORK/obj.err")"
fi

# ----------------------------------------------------- 4. ARM prefetch variant
echo "4) ARM prefetch macro"
if run "$CXX" "${CXXFLAGS[@]}" -DEMH_ENABLE_PREFETCH -fsyntax-only "$WORK/compile.cpp" 2>"$WORK/pf.err"; then
    pass "EMH_PREFETCH_ELEMENTS (ARM half-group prefetch) compiles"
else
    fail "ARM prefetch macro" "$(head -20 "$WORK/pf.err")"
fi

# --------------------------------------------- 5. fingerprint path + runtime
echo "5) code path and runtime"
if [ "$MODE" = "native-cross" ]; then
    if run "$CXX" "${CXXFLAGS[@]}" "$WORK/path.cpp" -o "$WORK/path" 2>"$WORK/path.err"; then
        if command -v qemu-aarch64 >/dev/null 2>&1; then
            PATHOUT=$(qemu-aarch64 "$WORK/path" 2>&1)
            printf '         %s\n' "$PATHOUT"
            pass "path probe ran under qemu"
        else
            skip "path probe run (qemu-aarch64 unavailable)"
        fi
    else
        fail "path probe build" "$(head -10 "$WORK/path.err")"
    fi

    if command -v qemu-aarch64 >/dev/null 2>&1; then
        if run "$CXX" "${CXXFLAGS[@]}" -static "$WORK/runtime.cpp" -o "$WORK/runtime" 2>"$WORK/rt.err" ||
            run "$CXX" "${CXXFLAGS[@]}" "$WORK/runtime.cpp" -o "$WORK/runtime" 2>>"$WORK/rt.err"; then
            if RT=$(qemu-aarch64 "$WORK/runtime" 2>&1); then
                printf '         %s\n' "$RT"
                pass "insert/find/erase/iterate sanity under qemu"
            else
                printf '         %s\n' "$RT"
                fail "runtime sanity under qemu"
            fi
        else
            fail "runtime test link" "$(head -10 "$WORK/rt.err")"
        fi
    else
        skip "runtime sanity (qemu-aarch64 unavailable)"
    fi
else
    # Compile-only: emihmap4 selects its scalar fingerprint path on aarch64
    # (the SIMD block is guarded by __SSE2__/_M_X64), so there is no NEON
    # instruction to run; the compile checks above are the verification.
    skip "runtime checks (compile-only mode; scalar fallback on aarch64)"
fi

# ------------------------------------------------------------------- summary
echo
if [ "$FAILED" -ne 0 ]; then
    printf 'RESULT: FAIL (%d checks, %d failed, %d skipped)\n' "$CHECKS" "$FAILED" "$SKIPPED"
    exit 1
fi
printf 'RESULT: PASS (%d checks, %d skipped)\n' "$CHECKS" "$SKIPPED"
