// unit/test_emilib_lifecycle.cpp
// Focused lifecycle tests for emilib SIMD-accelerated maps (emihmap1/2/3/4).
//
// Tests copy(), rehash(), clear+reinsert, move semantics, and erase patterns —
// areas where emilib implementations have had historical bugs:
//   - emihmap1/3 clone() sentinel memory leak when _num_buckets differs
//   - Uninitialized find() return iterators due to bit_mask optimization
//   - emhash6/7's erase() iterator _bmask initialized after modifying _bitmask
//
// emilib API notes:
//   - clone() is void clone(const HashMap& other) — copies FROM other INTO this
//   - emihmap1/2/3/4 erase() returns void; emilib1m also returns the next iterator
//
// These tests complement test_allocator.cpp (which excludes emilib because
// emilib does not support custom AllocT).
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "common/maps.hpp"
#include "common/trackers.hpp"
#include "emilib/emihmap1m.hpp"

#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <unordered_map>

// ============================================================================
// Type aliases for emilib-only maps
// ============================================================================
using EM2 = imap2<int, int>;
using EM3 = imap3<int, int>;
using EM4 = imap4<int, int>;
using EMS2 = imap2<std::string, std::string>;
using EMS3 = imap3<std::string, std::string>;

struct CollidingHash {
    static inline int calls = 0;
    size_t operator()(uint64_t) const noexcept {
        ++calls;
        return 0;
    }
};
using EM1M = emilib1m::HashMap<uint64_t, uint64_t, CollidingHash>;

// ============================================================================
// Copy constructor / clone() — historical bug: sentinel leak when bucket counts differ
// ============================================================================
TEST_CASE("emilib2 copy constructor preserves data") {
    for (int n : {1, 10, 100, 1000}) {
        EM2 orig;
        for (int i = 0; i < n; i++)
            orig[i] = i * 10;

        EM2 cloned(orig);
        CHECK(orig.size() == cloned.size());
        for (int i = 0; i < n; i++) {
            CHECK(cloned.at(i) == i * 10);
        }
    }
}

TEST_CASE("emilib3 clone() preserves data integrity") {
    for (int n : {1, 10, 100, 1000}) {
        EM3 orig;
        for (int i = 0; i < n; i++)
            orig[i] = i * 10;

        EM3 cloned;
        cloned.clone(orig);
        CHECK(orig.size() == cloned.size());
        for (int i = 0; i < n; i++) {
            CHECK(cloned.at(i) == i * 10);
        }
    }
}

TEST_CASE("emilib3 clone() with string keys") {
    EMS3 orig;
    for (int i = 0; i < 500; i++)
        orig["key_" + std::to_string(i)] = "val_" + std::to_string(i);

    EMS3 cloned;
    cloned.clone(orig);
    CHECK(orig.size() == cloned.size());
    for (int i = 0; i < 500; i++) {
        auto key = "key_" + std::to_string(i);
        CHECK(cloned.at(key) == "val_" + std::to_string(i));
    }
}

TEST_CASE("emilib clone() then modify original") {
    EM3 orig;
    for (int i = 0; i < 200; i++)
        orig[i] = i;

    EM3 cloned;
    cloned.clone(orig);
    orig.clear();
    for (int i = 0; i < 200; i++)
        orig[i] = i + 1000;

    // Cloned should be unaffected
    CHECK(cloned.size() == 200);
    for (int i = 0; i < 200; i++)
        CHECK(cloned.at(i) == i);
}

// ============================================================================
// Rehash() — historical bug: uninitialized find() iterators after rehash
// ============================================================================
TEST_CASE("emilib rehash preserves all elements") {
    EM3 map;
    for (int i = 0; i < 1000; i++)
        map[i] = i;

    map.rehash(5000);

    CHECK(map.size() == 1000);
    for (int i = 0; i < 1000; i++)
        CHECK(map.at(i) == i);
}

TEST_CASE("emilib rehash(0) forces rehash and preserves data") {
    EM2 map;
    for (int i = 0; i < 500; i++)
        map[i] = i * 2;

    map.rehash(0);

    CHECK(map.size() == 500);
    for (int i = 0; i < 500; i++)
        CHECK(map.at(i) == i * 2);
}

TEST_CASE("emilib4 find() returns valid iterator after rehash") {
    // Historical bug: find() returned uninitialized iterators due to
    // bit_mask optimization not being re-initialized after rehash
    EM4 map;
    for (int i = 0; i < 1000; i++)
        map[i] = i;

    map.rehash(4096);

    for (int i = 0; i < 1000; i++) {
        auto it = map.find(i);
        CHECK(it != map.end());
        CHECK(it->second == i);
    }

    // Find miss should also work
    for (int i = 1000; i < 1100; i++) {
        auto it = map.find(i);
        CHECK(it == map.end());
    }
}

TEST_CASE("emilib4: copy/move/erase/clear lifecycle with non-trivial values") {
    using Map4 = emilib4::HashMap<int, LeakTracker>;
    LeakTracker::reset();
    {
        Map4 map;
        for (int i = 0; i < 400; ++i)
            CHECK(map.emplace(i, LeakTracker("v" + std::to_string(i))).second);
        CHECK(LeakTracker::s_alive == 400);

        for (int i = 0; i < 400; i += 2)
            CHECK(map.erase(i) == 1);
        CHECK(map.size() == 200);

        Map4 copy(map);
        CHECK(copy.size() == 200);
        Map4 moved(std::move(copy));
        CHECK(moved.size() == 200);

        for (int i = 1; i < 400; i += 2)
            CHECK(moved.at(i).data == "v" + std::to_string(i));

        moved.clear();
        CHECK(moved.empty());
        // `map` still owns its 200 live values until it leaves this scope.
        CHECK(LeakTracker::s_alive == 200);
    }
    CHECK(LeakTracker::clean());
}

// ============================================================================
// clear() + reinsert — historical bug: uninitialized bucket fields
// ============================================================================
TEST_CASE("emilib clear() then reinsert preserves correctness") {
    EM3 map;
    for (int i = 0; i < 500; i++)
        map[i] = i;

    map.clear();
    CHECK(map.size() == 0);

    // Reinsert with different keys to stress bucket reuse
    for (int i = 0; i < 500; i++)
        map[i + 10000] = i + 1;

    CHECK(map.size() == 500);
    for (int i = 0; i < 500; i++)
        CHECK(map.at(i + 10000) == i + 1);
}

TEST_CASE("emilib multiple clear+reinsert cycles") {
    EM2 map;
    for (int cycle = 0; cycle < 10; cycle++) {
        for (int i = 0; i < 100; i++)
            map[i] = cycle * 100 + i;
        CHECK(map.size() == 100);
        for (int i = 0; i < 100; i++)
            CHECK(map.at(i) == cycle * 100 + i);
        map.clear();
        CHECK(map.size() == 0);
    }
}

// ============================================================================
// Move semantics — verify no dangling pointers or double-free
// ============================================================================
TEST_CASE("emilib move constructor preserves data") {
    EM3 orig;
    for (int i = 0; i < 500; i++)
        orig[i] = i;

    EM3 moved = std::move(orig);
    CHECK(moved.size() == 500);
    for (int i = 0; i < 500; i++)
        CHECK(moved.at(i) == i);

    // Original should be in valid empty state
    CHECK(orig.size() == 0);
}

TEST_CASE("emilib move assignment then use moved-from") {
    EM3 map1, map2;
    for (int i = 0; i < 300; i++)
        map1[i] = i;

    map2 = std::move(map1);

    // Reuse moved-from object
    for (int i = 0; i < 200; i++)
        map1[i] = i * 2;

    CHECK(map2.size() == 300);
    CHECK(map1.size() == 200);
    for (int i = 0; i < 300; i++)
        CHECK(map2.at(i) == i);
    for (int i = 0; i < 200; i++)
        CHECK(map1.at(i) == i * 2);
}

TEST_CASE("emilib swap two maps") {
    EM3 map1, map2;
    for (int i = 0; i < 100; i++)
        map1[i] = i;
    for (int i = 0; i < 50; i++)
        map2[i + 1000] = i + 1;

    map1.swap(map2);

    CHECK(map1.size() == 50);
    CHECK(map2.size() == 100);
    for (int i = 0; i < 50; i++)
        CHECK(map1.at(i + 1000) == i + 1);
    for (int i = 0; i < 100; i++)
        CHECK(map2.at(i) == i);
}

// ============================================================================
// erase() patterns — historical bug: _bmask init after modifying _bitmask
// ============================================================================
TEST_CASE("emilib erase by key preserves remaining elements") {
    EM3 map;
    for (int i = 0; i < 1000; i++)
        map[i] = i;

    // Erase every 3rd element
    std::vector<int> to_erase;
    for (int i = 0; i < 1000; i += 3)
        to_erase.push_back(i);

    for (int key : to_erase)
        CHECK(map.erase(key) > 0);

    CHECK(map.size() == 1000 - static_cast<int>(to_erase.size()));

    // Verify remaining elements
    for (int i = 0; i < 1000; i++) {
        if (i % 3 == 0) {
            CHECK(map.find(i) == map.end());
        } else {
            CHECK(map.at(i) == i);
        }
    }
}

TEST_CASE("emilib erase all elements then verify empty") {
    EM2 map;
    for (int i = 0; i < 500; i++)
        map[i] = i;

    for (int i = 0; i < 500; i++)
        CHECK(map.erase(i) > 0);

    CHECK(map.size() == 0);
    CHECK(map.empty());

    // Map should still be usable
    map[42] = 999;
    CHECK(map.at(42) == 999);
}

TEST_CASE("emilib erase and reinsert at same keys") {
    EM3 map;
    for (int i = 0; i < 300; i++)
        map[i] = i;

    // Erase half
    for (int i = 0; i < 150; i++)
        CHECK(map.erase(i) > 0);

    // Reinsert with different values
    for (int i = 0; i < 150; i++)
        map[i] = i + 1000;

    CHECK(map.size() == 300);
    for (int i = 0; i < 150; i++)
        CHECK(map.at(i) == i + 1000);
    for (int i = 150; i < 300; i++)
        CHECK(map.at(i) == i);
}

// ============================================================================
// String key lifecycle — comprehensive coverage for non-trivial types
// ============================================================================
TEST_CASE("emilib string key erase and reinsert cycle") {
    EMS3 map;
    for (int i = 0; i < 500; i++)
        map["key_" + std::to_string(i)] = "val_" + std::to_string(i);

    // Erase odd keys
    for (int i = 1; i < 500; i += 2)
        CHECK(map.erase("key_" + std::to_string(i)) > 0);

    CHECK(map.size() == 250);

    // Reinsert with new values
    for (int i = 1; i < 500; i += 2)
        map["key_" + std::to_string(i)] = "new_val_" + std::to_string(i);

    CHECK(map.size() == 500);
    for (int i = 0; i < 500; i++) {
        auto key = "key_" + std::to_string(i);
        if (i % 2 == 0)
            CHECK(map.at(key) == "val_" + std::to_string(i));
        else
            CHECK(map.at(key) == "new_val_" + std::to_string(i));
    }
}

TEST_CASE("emilib string key clone() and modify") {
    EMS3 orig;
    for (int i = 0; i < 200; i++)
        orig["k" + std::to_string(i)] = "v" + std::to_string(i);

    EMS3 cloned;
    cloned.clone(orig);

    // Modify cloned, original should be unaffected
    cloned["k0"] = "modified";
    CHECK(orig.at("k0") == "v0");
    CHECK(cloned.at("k0") == "modified");
}

// ============================================================================
// Iterator validity after modifications
// ============================================================================
TEST_CASE("emilib iterator visits all elements after rehash") {
    EM3 map;
    for (int i = 0; i < 500; i++)
        map[i] = i;

    map.rehash(2000);

    std::vector<int> keys;
    for (auto& p : map)
        keys.push_back(p.first);
    std::sort(keys.begin(), keys.end());

    CHECK(keys.size() == 500);
    for (int i = 0; i < 500; i++)
        CHECK(keys[i] == i);
}

TEST_CASE("emilib iterator after erase by key") {
    EM2 map;
    for (int i = 0; i < 200; i++)
        map[i] = i;

    // Erase even keys
    for (int i = 0; i < 200; i += 2)
        map.erase(i);

    std::vector<int> keys;
    for (auto& p : map)
        keys.push_back(p.first);
    std::sort(keys.begin(), keys.end());

    CHECK(keys.size() == 100);
    for (size_t i = 0; i < keys.size(); i++)
        CHECK(keys[i] == static_cast<int>(i * 2 + 1));
}

TEST_CASE("emilib1m iterator erase rebuilds placement metadata") {
    constexpr uint64_t n = 96; // More than one home group: exercises overflow counters.
    EM1M map;
    for (uint64_t i = 0; i < n; ++i)
        map.emplace(i, i + 1);

    bool overflowed = false;
    for (uint64_t i = 0; i < n; ++i) {
        const auto it = map.find(i);
        REQUIRE(it != map.end());
        CHECK(it->second == i + 1);
        overflowed = overflowed || EM1M::home_group(it.bucket()) != 0;
    }
    REQUIRE(overflowed);

    CollidingHash::calls = 0;
    for (auto it = map.begin(); it != map.end();) {
        if (it->first % 2 == 0)
            it = map.erase(it);
        else
            ++it;
    }
    CHECK(CollidingHash::calls == n / 2);
    CHECK(map.size() == n / 2);

    for (uint64_t i = 0; i < n; ++i) {
        const auto it = map.find(i);
        if (i % 2 == 0) {
            CHECK(it == map.end());
        } else {
            REQUIRE(it != map.end());
            CHECK(it->second == i + 1);
        }
    }

    for (uint64_t i = 0; i < n; i += 2)
        map.emplace(i, i + 1000);
    for (uint64_t i = 0; i < n; ++i) {
        const auto it = map.find(i);
        REQUIRE(it != map.end());
        CHECK(it->second == i + (i % 2 == 0 ? 1000 : 1));
    }

    EM1M copy(map);
    EM1M moved(std::move(copy));
    moved.rehash(n * 4);

    CollidingHash::calls = 0;
    for (auto it = moved.begin(); it != moved.end();)
        it = moved.erase(it);
    CHECK(CollidingHash::calls == n);
    CHECK(moved.empty());

    EM1M assigned;
    assigned.rehash(1024);
    assigned = map;
    CollidingHash::calls = 0;
    for (auto it = assigned.begin(); it != assigned.end();)
        it = assigned.erase(it);
    CHECK(CollidingHash::calls == n);
    CHECK(assigned.empty());

    // Repeated erase/reinsert reuses holes and rebuilds overflow metadata.
    for (int round = 0; round < 4; ++round) {
        for (uint64_t i = 0; i < n; ++i) {
            CHECK(map.erase(i) == 1);
            map.emplace(i, i + static_cast<uint64_t>(round));
        }
    }

    CollidingHash::calls = 0;
    for (auto it = map.begin(); it != map.end();)
        it = map.erase(it);
    CHECK(CollidingHash::calls == n);
    CHECK(map.empty());
}

TEST_CASE("emilib1m repeated iterator-erase churn preserves lookup metadata") {
    constexpr uint64_t n = 192;
    EM1M map;
    std::unordered_map<uint64_t, uint64_t> ref;
    for (uint64_t i = 0; i < n; ++i) {
        map.emplace(i, i + 1);
        ref.emplace(i, i + 1);
    }

    for (int round = 0; round < 12; ++round) {
        for (auto it = map.begin(); it != map.end();) {
            const uint64_t key = it->first;
            if ((key + static_cast<uint64_t>(round)) % 3 != 0) {
                it = map.erase(it);
                ref.erase(key);
            } else {
                ++it;
            }
        }

        for (uint64_t i = 0; i < n; i += 2) {
            const uint64_t value = i + static_cast<uint64_t>(round) + 1000;
            const bool inserted = map.emplace(i, value).second;
            const bool ref_inserted = ref.emplace(i, value).second;
            CHECK(inserted == ref_inserted);
        }

        if (round % 3 == 2)
            map.rehash(n * 2 + static_cast<size_t>(round) * 64);

        REQUIRE(map.size() == ref.size());
        for (uint64_t i = 0; i < n; ++i) {
            auto it = map.find(i);
            auto rit = ref.find(i);
            CHECK((it == map.end()) == (rit == ref.end()));
            if (rit != ref.end()) {
                REQUIRE(it != map.end());
                CHECK(it->second == rit->second);
            }
        }

        EM1M copy(map);
        for (const auto& entry : map) {
            auto it = copy.find(entry.first);
            REQUIRE(it != copy.end());
            CHECK(it->second == entry.second);
        }
        for (auto it = copy.begin(); it != copy.end();)
            it = copy.erase(it);
        CHECK(copy.empty());
    }

    CollidingHash::calls = 0;
    const auto remaining = static_cast<int>(map.size());
    for (auto it = map.begin(); it != map.end();)
        it = map.erase(it);
    CHECK(CollidingHash::calls == remaining);
    CHECK(map.empty());
}
