// Reproduce emhash9's anomalies from lserver.txt:
//  1. AccidentallyQuadratic: 10M operator[] insert from empty (no reserve)
//     + iterate + copy via emplace.  h9 5.02s vs martin 2.85s on lserver.
//  2. randomDistinct2 core: update-heavy ++hmap[key] with limited key range.
//     h9 37.76s vs h7 15.05s on lserver.
// Phase-split timing localizes which part is slow.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "emhash/hash_table7.hpp"
#include "emhash/hash_table9.hpp"
#include "martin/unordered_dense.h"

using u64 = uint64_t;

static inline double now_sec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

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

// AccidentallyQuadratic phases: grow-insert -> iterate -> copy
template <class Map>
static void aquad(const char* name) {
    Map m;
    m.max_load_factor(0.875);
    Rng rng(12345);
    double t0 = now_sec();
    for (int n = 0; n < 10'000'000; ++n)
        m[static_cast<int>(rng())];
    double t1 = now_sec();
    u64 sum = 0;
    for (auto const& kv : m)
        sum += (u64)kv.first + (u64)kv.second;
    double t2 = now_sec();
    Map m2;
    for (auto const& kv : m)
        m2.emplace(kv.first, kv.second);
    double t3 = now_sec();
    printf("%-9s aquad: insert %6.2f  iterate %6.2f  copy %6.2f  (size=%zu sum=%llu)\n", name, t1 - t0, t2 - t1,
           t3 - t2, m.size(), (unsigned long long)sum);
}

// randomDistinct2 core phase: bounded key range, update-dominant ++operator[]
template <class Map>
static void distinct_upd(const char* name, u64 max_rng, size_t ops, float lf) {
    Map m;
    m.max_load_factor(lf);
    Rng rng(786512);
    double t0 = now_sec();
    u64 checksum = 0;
    for (size_t i = 0; i < ops; ++i)
        checksum += ++m[static_cast<int>(rng() % max_rng)];
    double t1 = now_sec();
    printf("%-9s distinct(max=%llu lf=%.2f): %6.2f s  size=%zu checksum=%llu\n", name, (unsigned long long)max_rng,
           lf, t1 - t0, m.size(), (unsigned long long)checksum);
}

int main(int argc, char** argv) {
    // usage: anomaly9 [aquad|dist] [map_substring] [op_scale]
    const char* phase = argc > 1 ? argv[1] : "";
    const char* mf = argc > 2 ? argv[2] : "";
    size_t scale = argc > 3 ? (size_t)atoi(argv[3]) : 1;
    if (phase[0] == '\0' || phase[0] == 'a') {
        if (strstr("emhash7", mf) || mf[0] == '\0')
            aquad<emhash7::HashMap<int, int>>("emhash7");
        if (strstr("emhash9", mf) || mf[0] == '\0')
            aquad<emhash9::HashMap<int, int>>("emhash9");
        if (strstr("martin", mf) || mf[0] == '\0')
            aquad<ankerl::unordered_dense::map<int, int>>("martin");
    }
    if (phase[0] == '\0' || phase[0] == 'd') {
        size_t ops = 20000000 / scale;
        const float lf = argc > 4 ? (float)atof(argv[4]) : 0.875f;
        if (strstr("emhash7", mf) || mf[0] == '\0')
            distinct_upd<emhash7::HashMap<int, u64>>("emhash7", 500000, ops, lf);
        if (strstr("emhash9", mf) || mf[0] == '\0')
            distinct_upd<emhash9::HashMap<int, u64>>("emhash9", 500000, ops, lf);
        if (strstr("martin", mf) || mf[0] == '\0')
            distinct_upd<ankerl::unordered_dense::map<int, u64>>("martin", 500000, ops, lf);
    }
    return 0;
}
