// unit/test_lru.cpp
// Coverage for the two dedicated LRU caches:
//   - include/emhash/lru_size.hpp : size-based eviction (emlru_size::lru_cache)
//   - include/emhash/lru_time.hpp : TTL-based eviction  (emlru_time::lru_cache)
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "emhash/lru_size.hpp"
#include "emhash/lru_time.hpp"

#include <chrono>
#include <utility>

namespace {
// Busy-wait without <thread> so the test does not need -pthread on its own.
void spin_ms(int ms) {
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(ms)) {}
}
} // namespace

// ============================================================================
// lru_size: size-based eviction
// ============================================================================
TEST_CASE("lru_size: basic CRUD") {
    emlru_size::lru_cache<int, int> cache(8);
    CHECK(cache.empty());
    CHECK(cache.size() == 0);

    auto first = cache.insert(1, 100);
    CHECK(first.second);
    CHECK(cache.contains(1));
    CHECK(cache.count(1) == 1);

    auto duplicate = cache.insert(1, 101);
    CHECK_FALSE(duplicate.second);
    CHECK(cache.find(1) != cache.end());
    // insert() does not overwrite an existing value (std::unordered_map::insert semantics).
    CHECK(cache.find(1)->second == 100);

    cache[2] = 200;
    CHECK(cache.size() == 2);
    CHECK(cache[1] == 100);

    int value = 0;
    CHECK(cache.try_get(2, value));
    CHECK(value == 200);
    CHECK_FALSE(cache.try_get(999, value));

    CHECK(cache.erase(1) == 1);
    CHECK_FALSE(cache.contains(1));
    CHECK(cache.erase(999) == 0);
    CHECK(cache.size() == 1);

    cache.clear();
    CHECK(cache.empty());
}

TEST_CASE("lru_size: iteration visits every live entry") {
    emlru_size::lru_cache<int, int> cache(16);
    for (int i = 0; i < 100; ++i)
        cache[i] = i * 10;

    int count = 0;
    long long sum = 0;
    for (auto it = cache.begin(); it != cache.end(); ++it) {
        ++count;
        sum += it->second;
    }
    CHECK(count == 100);
    CHECK(sum == 100LL * 99 / 2 * 10);
}

TEST_CASE("lru_size: copy and move preserve entries") {
    emlru_size::lru_cache<int, int> original(8);
    for (int i = 0; i < 20; ++i)
        original[i] = i;

    emlru_size::lru_cache<int, int> copy(original);
    CHECK(copy.size() == original.size());
    CHECK(copy.contains(19));

    emlru_size::lru_cache<int, int> moved(std::move(copy));
    CHECK(moved.size() == original.size());
    CHECK(moved.contains(0));

    emlru_size::lru_cache<int, int> assigned(4);
    assigned = original;
    CHECK(assigned.size() == original.size());
    CHECK(assigned.contains(10));
}

TEST_CASE("lru_size: eviction keeps the cache bounded") {
    constexpr uint32_t max_buckets = 64;
    emlru_size::lru_cache<int, int> cache(8, max_buckets);

    for (int i = 0; i < 2000; ++i) {
        cache.insert(i, i);
        REQUIRE(cache.size() <= 4u * max_buckets);
    }

    CHECK(cache.size() < 2000);
    // The most recently inserted key has the highest LRU order and survives.
    CHECK(cache.contains(1999));

    auto it = cache.find(1999);
    REQUIRE(it != cache.end());
    cache.erase(it);
    CHECK_FALSE(cache.contains(1999));

    cache.clear();
    CHECK(cache.empty());
}

// ============================================================================
// lru_time: TTL-based eviction
// ============================================================================
TEST_CASE("lru_time: basic CRUD") {
    emlru_time::lru_cache<int, int> cache(8);
    CHECK(cache.empty());
    CHECK(cache.size() == 0);

    auto first = cache.insert(1, 100);
    CHECK(first.second);
    CHECK(cache.contains(1));
    CHECK(cache.count(1) == 1);
    CHECK(cache.find(1)->second == 100);

    cache[2] = 200;
    CHECK(cache.size() == 2);
    CHECK(cache[1] == 100);

    int value = 0;
    CHECK(cache.try_get(2, value));
    CHECK(value == 200);
    CHECK_FALSE(cache.try_get(999, value));

    CHECK(cache.erase(2) == 1);
    CHECK_FALSE(cache.contains(2));
    CHECK(cache.erase(999) == 0);

    cache.clear();
    CHECK(cache.empty());
}

TEST_CASE("lru_time: copy and move preserve entries") {
    emlru_time::lru_cache<int, int> original(8);
    for (int i = 0; i < 20; ++i)
        original[i] = i;

    emlru_time::lru_cache<int, int> copy(original);
    CHECK(copy.size() == original.size());
    CHECK(copy.contains(19));

    emlru_time::lru_cache<int, int> moved(std::move(copy));
    CHECK(moved.size() == original.size());
    CHECK(moved.contains(0));
}

// EMHASH_LRU_TIME freezes the clock, so TTL expiry cannot be observed there.
#if !defined(EMHASH_LRU_TIME) || EMHASH_LRU_TIME <= 0
TEST_CASE("lru_time: expired entries are hidden and swept") {
    emlru_time::lru_cache<int, int> cache(8);
    cache.insert(1, 100);
    REQUIRE(cache.contains(1));

    // Re-inserting an existing key sets a per-entry TTL (1 ms here).
    cache.insert(1, 100, 1);
    spin_ms(5);

    CHECK(cache.find(1) == cache.end());
    CHECK_FALSE(cache.contains(1));
    // A lookup only hides the expired entry; clear_timeout() reclaims it.
    cache.clear_timeout();
    CHECK(cache.size() == 0);
}
#endif
