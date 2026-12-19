// Inline audit: exercises high-frequency paths of each map in dedicated
// noinline wrapper functions containing ONLY the timed loop, so disassembly
// can attribute out-of-line member calls per op without setup noise.
// Compiled with gcc and clang, then compared via scripts/audit_calls.sh.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "emhash/hash_table7.hpp"
#include "emhash/hash_table8.hpp"
#include "emhash/hash_table9.hpp"
#include "emilib/emihmap1.hpp"
#include "emilib/emihmap1m.hpp"
#include "emilib/emihmap2.hpp"
#include "emilib/emihmap3.hpp"
#include "emilib/emihmap4.hpp"
#include "martin/unordered_dense.h"

using u64 = uint64_t;

struct H {
    size_t operator()(int64_t k) const noexcept { return std::hash<int64_t>{}(k); }
};

struct Rng {
    u64 x;
    explicit Rng(u64 s) : x(s) {}
    u64 operator()() {
        x += 0x9E3779B97F4A7C15ull;
        u64 z = x;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
};

static inline double now_sec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static const size_t N = 200000;    // steady map size
static const size_t LOOP = 800000; // timed iterations

// Op selection bitmask set from argv (bit0=a1_find_hit ... bit6=a7_erase_begin).
static unsigned g_op_mask = 0x7f;

static std::vector<int64_t> make_keys() {
    Rng rng(2024);
    std::vector<int64_t> keys(N);
    for (auto& k : keys)
        k = (int64_t)rng();
    return keys;
}

template <class Map>
static void fill(Map& m, const std::vector<int64_t>& keys) {
    m.max_load_factor(0.875f);
    for (auto k : keys)
        (void)m.emplace(k, 0);
}

// a1: find (hit)
template <class Map>
__attribute__((noinline)) static u64 a1_find_hit(Map& m, const std::vector<int64_t>& keys) {
    u64 s = 0;
    const auto t0 = now_sec();
    for (size_t i = 0; i < LOOP; ++i) {
        auto it = m.find(keys[i % N]);
        s += it == m.end() ? 1 : (u64)it->second;
    }
    printf("    a1_find_hit      %7.3f s\n", now_sec() - t0);
    return s;
}

// a2: find (miss)
template <class Map>
__attribute__((noinline)) static u64 a2_find_miss(Map& m, const std::vector<int64_t>& keys) {
    u64 s = 0;
    const auto t0 = now_sec();
    for (size_t i = 0; i < LOOP; ++i) {
        auto it = m.find(keys[i % N] ^ (int64_t)0x5A5A5A5A5A5A5A5All);
        s += it == m.end() ? 1 : (u64)it->second;
    }
    printf("    a2_find_miss     %7.3f s\n", now_sec() - t0);
    return s;
}

// a3: insert new (grow from empty, includes rehash); m must be empty
template <class Map>
__attribute__((noinline)) static u64 a3_insert_new(Map& m, Rng& rng) {
    u64 s = 0;
    const auto t0 = now_sec();
    for (size_t i = 0; i < LOOP; ++i)
        s += (u64)m.emplace((int64_t)rng(), 0).second;
    printf("    a3_insert_new    %7.3f s\n", now_sec() - t0);
    return s;
}

// a4: operator[] update (existing key)
template <class Map>
__attribute__((noinline)) static u64 a4_update(Map& m, const std::vector<int64_t>& keys) {
    u64 s = 0;
    const auto t0 = now_sec();
    for (size_t i = 0; i < LOOP; ++i) {
        auto& v = m[keys[i % N]];
        v = (int)(i & 0xff);
        s += (u64)v;
    }
    printf("    a4_update        %7.3f s\n", now_sec() - t0);
    return s;
}

// a5: erase(key) + emplace back (steady churn)
template <class Map>
__attribute__((noinline)) static u64 a5_erase_key(Map& m, const std::vector<int64_t>& keys) {
    u64 s = 0;
    const auto t0 = now_sec();
    for (size_t i = 0; i < LOOP; ++i) {
        const int64_t k = keys[i % N];
        s += (u64)m.erase(k);
        (void)m.emplace(k, 0);
    }
    printf("    a5_erase_key     %7.3f s\n", now_sec() - t0);
    return s;
}

// a6: full iteration (4 passes over N entries)
template <class Map>
__attribute__((noinline)) static u64 a6_iterate(Map& m, const std::vector<int64_t>&) {
    u64 s = 0;
    const auto t0 = now_sec();
    for (int round = 0; round < 4; ++round) {
        for (auto it = m.begin(); it != m.end(); ++it)
            s += (u64)it->first;
    }
    printf("    a6_iterate       %7.3f s\n", now_sec() - t0);
    return s;
}

// a7: erase(begin()) + emplace (steady churn)
template <class Map>
__attribute__((noinline)) static u64 a7_erase_begin(Map& m, Rng& rng) {
    u64 s = 0;
    const auto t0 = now_sec();
    for (size_t i = 0; i < LOOP; ++i) {
        m.erase(m.begin());
        (void)m.emplace((int64_t)rng(), 0);
    }
    printf("    a7_erase_begin   %7.3f s\n", now_sec() - t0);
    return s;
}

template <class Map>
static void audit_map(const char* name) {
    auto keys = make_keys();
    printf("%s:\n", name);
    u64 sink = 0;
    {
        Map m;
        fill(m, keys);
        if (g_op_mask & 1)
            sink += a1_find_hit(m, keys);
        if (g_op_mask & 2)
            sink += a2_find_miss(m, keys);
    }
    {
        Map m;
        Rng rng3(777);
        if (g_op_mask & 4)
            sink += a3_insert_new(m, rng3);
    }
    {
        Map m;
        fill(m, keys);
        if (g_op_mask & 8)
            sink += a4_update(m, keys);
        if (g_op_mask & 16)
            sink += a5_erase_key(m, keys);
        if (g_op_mask & 32)
            sink += a6_iterate(m, keys);
    }
    {
        Map m;
        fill(m, keys);
        Rng rng(987);
        if (g_op_mask & 64)
            sink += a7_erase_begin(m, rng);
    }
    printf("    sink=%llx\n", (unsigned long long)(sink & 0xffff));
}

// Usage: inline_audit [op_list|all] [map_substring]
//   op_list: comma-separated 1..7 selecting a1..a7 (default: all)
//   map_substring: run only maps whose name contains it (default: all)
int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "all") != 0) {
        unsigned mask = 0;
        for (const char* p = argv[1]; *p; ++p)
            if (*p >= '1' && *p <= '7')
                mask |= 1u << (*p - '1');
        if (mask)
            g_op_mask = mask;
    }
    const char* name_filter = argc > 2 ? argv[2] : "";
    if (strstr("emhash7", name_filter) || name_filter[0] == '\0')
        audit_map<emhash7::HashMap<int64_t, int, H>>("emhash7");
    if (strstr("emhash8", name_filter) || name_filter[0] == '\0')
        audit_map<emhash8::HashMap<int64_t, int, H>>("emhash8");
    if (strstr("emhash9", name_filter) || name_filter[0] == '\0')
        audit_map<emhash9::HashMap<int64_t, int, H>>("emhash9");
    if (strstr("emilib1", name_filter) || name_filter[0] == '\0')
        audit_map<emilib1::HashMap<int64_t, int, H>>("emilib1");
    if (strstr("emilib1m", name_filter) || name_filter[0] == '\0')
        audit_map<emilib1m::HashMap<int64_t, int, H>>("emilib1m");
    if (strstr("emilib2", name_filter) || name_filter[0] == '\0')
        audit_map<emilib2::HashMap<int64_t, int, H>>("emilib2");
    if (strstr("emilib3", name_filter) || name_filter[0] == '\0')
        audit_map<emilib3::HashMap<int64_t, int, H>>("emilib3");
    if (strstr("emilib4", name_filter) || name_filter[0] == '\0')
        audit_map<emilib4::HashMap<int64_t, int, H>>("emilib4");
    if (strstr("ankerl", name_filter) || name_filter[0] == '\0')
        audit_map<ankerl::unordered_dense::map<int64_t, int, H>>("ankerl");
    return 0;
}
