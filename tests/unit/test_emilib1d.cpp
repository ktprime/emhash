// Correctness coverage for the opt-in append-only emihmap1 variant selected by
// EMH_MAP1_APPEND_ONLY (emilib::HashMap -> emihmap1d.hpp).
#define EMH_MAP1_APPEND_ONLY 1
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <cstdint>
#include <unordered_map>
#include <utility>

#include "emilib/emihmap1.hpp"

namespace {

using Map = emilib::HashMap<int, int>;

} // namespace

TEST_CASE("emihmap1d: crud iteration copy/move and reuse") {
    Map m;
    m.reserve(512);
    for (int i = 0; i < 300; ++i) {
        const auto r = m.emplace(i, i * 2);
        CHECK(r.second);
        m[i + 300] = i;
    }
    CHECK(m.size() == 600);

    long long key_sum = 0;
    for (const auto& kv : m)
        key_sum += kv.first;
    CHECK(key_sum == 600LL * 599 / 2);

    for (int i = 0; i < 600; ++i) {
        const auto it = m.find(i);
        REQUIRE(it != m.end());
        CHECK(it->second == (i < 300 ? i * 2 : i - 300));
    }

    Map copy(m);
    CHECK(copy.size() == m.size());
    Map moved(std::move(copy));
    CHECK(moved.size() == m.size());
    Map assigned;
    assigned = m;
    CHECK(assigned.size() == m.size());

    CHECK(m.erase(0) == 1);
    CHECK(m.erase(0) == 0);
    for (int i = 1; i < 600; ++i)
        CHECK(m.erase(i) == 1);
    CHECK(m.empty());

    // Reinsert after mass erase exercises value-array reuse/compaction.
    for (int i = 0; i < 200; ++i)
        m.emplace(i, -i);
    CHECK(m.size() == 200);
    for (int i = 0; i < 200; ++i) {
        const auto it = m.find(i);
        REQUIRE(it != m.end());
        CHECK(it->second == -i);
    }

    m.clear();
    CHECK(m.empty());
    CHECK(m.begin() == m.end());
}

TEST_CASE("emihmap1d: differential random ops vs std::unordered_map") {
    Map m;
    std::unordered_map<int, int> ref;
    uint32_t seed = 0x12345678u;

    for (int step = 0; step < 5000; ++step) {
        seed = seed * 1664525u + 1013904223u;
        const int k = static_cast<int>((seed >> 16) % 256u);
        switch (step % 3) {
        case 0: {
            const int v = step * 3;
            CHECK(m.emplace(k, v).second == ref.emplace(k, v).second);
            break;
        }
        case 1:
            m[k] = step;
            ref[k] = step;
            break;
        default:
            CHECK(m.erase(k) == ref.erase(k));
            break;
        }
    }

    REQUIRE(m.size() == ref.size());
    for (const auto& kv : ref) {
        const auto it = m.find(kv.first);
        REQUIRE(it != m.end());
        CHECK(it->second == kv.second);
    }
    for (const auto& kv : m) {
        const auto it = ref.find(kv.first);
        REQUIRE(it != ref.end());
        CHECK(it->second == kv.second);
    }
}
