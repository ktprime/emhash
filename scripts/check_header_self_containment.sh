#!/usr/bin/env bash
# Compile each public header on its own and check mixed include-order groups.
#
# A header can pass the normal test suite simply because another header was
# included first. The standalone pass catches missing own includes; the group
# pass catches macro/type collisions between implementations that users may
# include in either order.
#
# Usage: bash scripts/check_header_self_containment.sh
#        CXX=clang++ bash scripts/check_header_self_containment.sh

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
CXX="${CXX:-g++}"
STD="${STD:-c++17}"
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

INCLUDES=(-I"$ROOT_DIR/include")
CXXFLAGS=(-std="$STD" -O0 -Wall -Wextra -Wno-unused-parameter)

headers=()
while IFS= read -r path; do
    rel="${path#"$ROOT_DIR"/include/}"
    case "$rel" in
        emilib/sse2neon_min.h) continue ;; # platform shim, included only by emilib headers
    esac
    headers+=("$rel")
done < <(find "$ROOT_DIR/include/emhash" "$ROOT_DIR/include/emilib" -maxdepth 1 \
             -type f \( -name '*.hpp' -o -name '*.h' \) | sort)

echo "== standalone header compile (${#headers[@]} headers) =="
for rel in "${headers[@]}"; do
    src="$TMP_DIR/standalone.cpp"
    printf '#include <%s>\nint main() { return 0; }\n' "$rel" > "$src"
    if ! "$CXX" "${CXXFLAGS[@]}" "${INCLUDES[@]}" -fsyntax-only "$src" >"$TMP_DIR/out.log" 2>&1; then
        echo "FAIL standalone: $rel" >&2
        cat "$TMP_DIR/out.log" >&2
        exit 1
    fi
done
echo "all public headers compile standalone"

# All supported maps/sets together, in both orders. emihmap1d/1m are mutually
# exclusive variants of emihmap1 and therefore checked separately below.
map_headers=(
    emhash/hash_table5.hpp emhash/hash_table6.hpp emhash/hash_table7.hpp
    emhash/hash_table8.hpp emhash/hash_table9.hpp
    emhash/hash_set2.hpp emhash/hash_set3.hpp emhash/hash_set4.hpp emhash/hash_set8.hpp
    emhash/lru_size.hpp emhash/lru_time.hpp emhash/version.hpp
    emilib/emihmap1.hpp emilib/emihmap2.hpp emilib/emihmap3.hpp emilib/emihmap4.hpp
    emilib/emihset2.hpp emilib/emihset3.hpp
)

for order in forward reverse; do
    src="$TMP_DIR/group_${order}.cpp"
    : > "$src"
    if [ "$order" = forward ]; then
        ordered=("${map_headers[@]}")
    else
        ordered=()
        for ((i = ${#map_headers[@]} - 1; i >= 0; --i)); do
            ordered+=("${map_headers[$i]}")
        done
    fi
    for rel in "${ordered[@]}"; do
        printf '#include <%s>\n' "$rel" >> "$src"
    done
    printf 'int main() { return 0; }\n' >> "$src"
    if ! "$CXX" "${CXXFLAGS[@]}" "${INCLUDES[@]}" -fsyntax-only "$src" >"$TMP_DIR/out.log" 2>&1; then
        echo "FAIL include-order group: $order" >&2
        cat "$TMP_DIR/out.log" >&2
        exit 1
    fi
done
echo "mixed include groups compile in forward and reverse order"

# Experimental variants: direct include and opt-in selection through hmap1.
# The two variants expose the map in different namespaces: the append-only
# variant (emihmap1d) keeps emilib::HashMap, while the default header and the
# META32 alias (emilib1m) live in emilib1.
for variant in emihmap1d emihmap1m; do
    src="$TMP_DIR/variant_${variant}.cpp"
    if [ "$variant" = emihmap1d ]; then
        printf '#define EMH_MAP1_APPEND_ONLY 1\n#include <emilib/emihmap1.hpp>\n' > "$src"
        ns=emilib
    else
        printf '#define EMILIB1_META32 1\n#include <emilib/emihmap1.hpp>\n' > "$src"
        ns=emilib1
    fi
    cat >> "$src" <<EOF
int main() {
    ${ns}::HashMap<int, int> m;
    m[1] = 2;
    return m.size() == 1 ? 0 : 1;
}
EOF
    if ! "$CXX" "${CXXFLAGS[@]}" "${INCLUDES[@]}" "$src" -o "$TMP_DIR/variant" >"$TMP_DIR/out.log" 2>&1; then
        echo "FAIL experimental variant: $variant" >&2
        cat "$TMP_DIR/out.log" >&2
        exit 1
    fi
    "$TMP_DIR/variant"
    echo "$variant opt-in smoke test passed"
done
