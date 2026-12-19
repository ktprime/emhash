#!/usr/bin/env bash
# Verify the amalgamated single-header distribution (dist/emhash.hpp).
#
# Two regressions this guards against, both of which shipped silently before:
#   1. a header missing from amalgamate.sh's HEADERS list (hash_table9.hpp was
#      absent from every release until 1.4.1, so emhash9 was not in dist/);
#   2. a header listed but not present on disk, which only printed a WARNING
#      and still exited 0.
#
# Usage: ./scripts/check_amalgamation.sh    (CXX=clang++ ./scripts/check_amalgamation.sh)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
AMALGAMATE="$SCRIPT_DIR/amalgamate.sh"
OUTPUT="$ROOT_DIR/dist/emhash.hpp"
CXX="${CXX:-g++}"

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

version="$(tr -d '[:space:]' < "$ROOT_DIR/VERSION")"
log="$(bash "$AMALGAMATE" "$version" 2>&1)"
printf '%s\n' "$log"

if printf '%s\n' "$log" | grep -q '^WARNING:'; then
    echo "error: amalgamate.sh skipped a header; the HEADERS list has an entry" >&2
    echo "       that does not exist under include/." >&2
    exit 1
fi

# Every header the script lists must have produced a section marker in the output.
mapfile -t headers < <(sed -nE 's/^[[:space:]]*"((emhash|emilib)\/[^"]*)"[[:space:]]*$/\1/p' "$AMALGAMATE")
if [ "${#headers[@]}" -eq 0 ]; then
    echo "error: could not parse the HEADERS list out of $AMALGAMATE" >&2
    exit 1
fi

missing=0
for header in "${headers[@]}"; do
    if ! grep -qxF "// $header" "$OUTPUT"; then
        echo "error: $header is listed in amalgamate.sh but missing from $OUTPUT" >&2
        missing=1
    fi
done
[ "$missing" -eq 0 ] || exit 1
echo "all ${#headers[@]} listed headers are present in $OUTPUT"

# The reverse direction: a public header may be added to include/ without being
# added to the amalgamation (that is how hash_table9.hpp went missing).
# Experimental variants are deliberately left out; the SSE2 shim is inlined into
# the output instead of getting its own section, which is why it stays unlisted.
UNLISTED_OK=(
    "emilib/emihmap1d.hpp"
    "emilib/emihmap1m.hpp"
    "emilib/sse2neon_min.h"
)
listed="$(printf '%s\n' "${headers[@]}")"
uncovered=()
while IFS= read -r path; do
    rel="${path#"$ROOT_DIR"/include/}"
    if printf '%s\n' "$listed" | grep -qxF "$rel"; then
        continue
    fi
    for ok in "${UNLISTED_OK[@]}"; do
        if [ "$rel" = "$ok" ]; then
            continue 2
        fi
    done
    uncovered+=("$rel")
done < <(find "$ROOT_DIR/include/emhash" "$ROOT_DIR/include/emilib" -maxdepth 1 \
             -type f \( -name '*.hpp' -o -name '*.h' \) | sort)

if [ "${#uncovered[@]}" -ne 0 ]; then
    echo "error: public header(s) missing from amalgamate.sh HEADERS:" >&2
    printf '       %s\n' "${uncovered[@]}" >&2
    echo "       add them to HEADERS, or to UNLISTED_OK here with a reason" >&2
    exit 1
fi
echo "no public header is left out of the amalgamation"

# The output must not depend on a sibling file, and the ARM shim has to be
# inlined: without it a NEON target cannot build the single header at all.
if grep -q '#include "sse2neon_min\.h"' "$OUTPUT"; then
    echo "error: $OUTPUT still includes sse2neon_min.h; the shim must be inlined" >&2
    exit 1
fi
if ! grep -qF 'emilib/sse2neon_min.h (inlined for the single-header distribution)' "$OUTPUT"; then
    echo "error: $OUTPUT is missing the inlined SSE2-to-NEON shim" >&2
    exit 1
fi
echo "dist/emhash.hpp has no sibling-file dependency and carries the ARM shim"

# The generated header must be self-sufficient: build and run one TU that
# includes nothing but dist/emhash.hpp and instantiates every map it carries.
cat > "$TMP_DIR/all_maps.cpp" <<'EOF'
#include "emhash.hpp"

#include <cstdio>

template <typename M>
static int check_map(const char* name) {
    M map;
    map.insert({typename M::key_type(1), typename M::mapped_type()});
    map[typename M::key_type(2)] = typename M::mapped_type();
    const auto size = static_cast<unsigned long long>(map.size());
    const auto hits = static_cast<unsigned long long>(map.count(typename M::key_type(1)));
    if (size != 2 || hits != 1) {
        std::printf("FAIL %s: size=%llu count=%llu\n", name, size, hits);
        return 1;
    }
    map.erase(typename M::key_type(1));
    if (map.size() != 1) {
        std::printf("FAIL %s: size after erase=%llu\n", name,
                    static_cast<unsigned long long>(map.size()));
        return 1;
    }
    return 0;
}

int main() {
    int failures = 0;
    failures += check_map<emhash5::HashMap<int, int>>("emhash5");
    failures += check_map<emhash6::HashMap<int, int>>("emhash6");
    failures += check_map<emhash7::HashMap<int, int>>("emhash7");
    failures += check_map<emhash8::HashMap<int, int>>("emhash8");
    failures += check_map<emhash9::HashMap<int, int>>("emhash9");
    failures += check_map<emilib1::HashMap<int, int>>("emilib1");
    failures += check_map<emilib2::HashMap<int, int>>("emilib2");
    failures += check_map<emilib3::HashMap<int, int>>("emilib3");
    failures += check_map<emilib4::HashMap<int, int>>("emilib4");
    if (failures != 0) {
        std::printf("%d map(s) failed\n", failures);
        return 1;
    }
    std::printf("all 9 maps built from dist/emhash.hpp work\n");
    return 0;
}
EOF

"$CXX" -std=c++17 -O1 -Wall -Wextra -Wno-unused-parameter \
    -I"$ROOT_DIR/dist" "$TMP_DIR/all_maps.cpp" -o "$TMP_DIR/all_maps"
"$TMP_DIR/all_maps"

# Same translation unit for arm64: the inlined shim is only selected there, so
# an x86-only run cannot see it. Skip when no cross compiler is installed
# (the CI arm64-cross job always provides one).
ARM_CXX="${ARM_CXX:-aarch64-linux-gnu-g++}"
if command -v "$ARM_CXX" >/dev/null 2>&1; then
    "$ARM_CXX" -std=c++17 -O1 -Wall -Wextra -Wno-unused-parameter \
        -I"$ROOT_DIR/dist" -fsyntax-only "$TMP_DIR/all_maps.cpp"
    echo "dist/emhash.hpp compiles standalone on aarch64"
else
    echo "note: $ARM_CXX not found; skipping the aarch64 self-containment check"
fi
