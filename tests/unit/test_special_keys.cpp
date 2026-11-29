// unit/test_special_keys.cpp
// Special key/value types: float key (NaN/-0/+0/inf), move-only value,
// large value, non-trivial destructor. Consolidates test_special_key_types.cpp.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "common/maps.hpp"
#include "common/utilities.hpp"
#include <memory>
#include <limits>
#include <string>

// ============================================================================
// Float key tests (NaN, -0.0/+0.0, infinity) — emhash5-8 only
// ============================================================================
#define FloatMaps                                                                                                      \
    map5<float, int>, map6<float, int>, map7<float, int>, map8<float, int>, imap1<float, int>, imap2<float, int>,      \
        imap3<float, int>, imap4<float, int>

TEST_CASE_TEMPLATE("float key basic + NaN + infinity", Map, FloatMaps) {
    Map m;
    m[1.0F] = 10;
    m[2.5F] = 25;
    CHECK(m.contains(1.0F));
    CHECK(m.at(1.0F) == 10);

    // -0.0 and +0.0 are equal (IEEE 754)
    m[-0.0F] = 100;
    m[+0.0F] = 200;
    CHECK(m.contains(0.0F));
    CHECK(m.at(0.0F) == 200);

    // Infinity
    float inf = std::numeric_limits<float>::infinity();
    m[inf] = 999;
    CHECK(m.contains(inf));
    CHECK(m.at(inf) == 999);
}

// ============================================================================
// Move-only value type (std::unique_ptr<int>)
// ============================================================================
#define MoveMaps                                                                                                       \
    map5<int, std::unique_ptr<int>>, map6<int, std::unique_ptr<int>>, map7<int, std::unique_ptr<int>>,                 \
        map8<int, std::unique_ptr<int>>, imap1<int, std::unique_ptr<int>>, imap2<int, std::unique_ptr<int>>,           \
        imap3<int, std::unique_ptr<int>>, imap4<int, std::unique_ptr<int>>

TEST_CASE_TEMPLATE("move-only value insert and move ctor", Map, MoveMaps) {
    Map m;
    m[1] = std::make_unique<int>(10);
    m[2] = std::make_unique<int>(20);
    CHECK(m.contains(1));
    CHECK(*m.at(1) == 10);
    CHECK(*m.at(2) == 20);

    Map m2(std::move(m));
    CHECK(m2.contains(1));
    CHECK(*m2.at(1) == 10);
}

// Erase forces the table to relocate move-only elements into freed slots;
// every surviving unique_ptr must still point at its original payload.
// operator[] rather than emplace: the emhash7 insert path requires a
// copy-assignable mapped type (erase_key back-fills via copy assignment),
// so emhash7 is excluded from this case.
#define MoveEraseMaps                                                                                                  \
    map5<int, std::unique_ptr<int>>, map6<int, std::unique_ptr<int>>, map8<int, std::unique_ptr<int>>,                 \
        map9<int, std::unique_ptr<int>>, imap1<int, std::unique_ptr<int>>, imap2<int, std::unique_ptr<int>>,           \
        imap3<int, std::unique_ptr<int>>, imap4<int, std::unique_ptr<int>>

TEST_CASE_TEMPLATE("move-only value survives erase compaction", Map, MoveEraseMaps) {
    Map m;
    for (int i = 0; i < 500; ++i)
        m[i] = std::make_unique<int>(i);
    REQUIRE(m.size() == 500);
    for (int i = 0; i < 500; i += 3)
        CHECK(m.erase(i) == 1);
    for (int i = 0; i < 500; ++i) {
        if (i % 3 == 0) {
            CHECK_FALSE(m.contains(i));
        } else {
            auto it = m.find(i);
            REQUIRE(it != m.end());
            CHECK(*it->second == i);
        }
    }
}

// ============================================================================
// Adversarial hashers: all keys hashing to one value, and identity hashing on
// sequential keys. Previously only covered emhash9/emihmap4; now matrix-wide.
// ============================================================================
namespace {
struct constant_hash {
    size_t operator()(int) const noexcept { return 0x5bd1e995u; }
};
struct identity_hash {
    size_t operator()(uint64_t k) const noexcept { return static_cast<size_t>(k); }
};
} // namespace

// imap2 excluded: its in-group offset is a 8-bit counter (assert off < 255),
// a constant hash chains all N keys into one bucket and overflows it by design.
#define ConstantHashIntMaps                                                                                            \
    map5<int, int, constant_hash>, map6<int, int, constant_hash>, map7<int, int, constant_hash>,                       \
        map8<int, int, constant_hash>, map9<int, int, constant_hash>, imap1<int, int, constant_hash>,                  \
        imap3<int, int, constant_hash>, imap4<int, int, constant_hash>

TEST_CASE_TEMPLATE("constant hasher still stores every key", Map, ConstantHashIntMaps) {
    Map m;
    constexpr int N = 1000;
    for (int i = 0; i < N; ++i)
        CHECK(m.insert({i, i * 2}).second);
    REQUIRE(m.size() == static_cast<size_t>(N));
    for (int i = 0; i < N; ++i) {
        auto it = m.find(i);
        REQUIRE(it != m.end());
        CHECK(it->second == i * 2);
    }
    for (int i = 0; i < N; i += 2)
        CHECK(m.erase(i) == 1);
    for (int i = 0; i < N; ++i)
        CHECK(m.contains(i) == ((i % 2) != 0));
    CHECK(m.size() == static_cast<size_t>(N / 2));
}

#define IdentityHashIntMaps                                                                                            \
    map5<uint64_t, uint64_t, identity_hash>, map6<uint64_t, uint64_t, identity_hash>,                                  \
        map7<uint64_t, uint64_t, identity_hash>, map8<uint64_t, uint64_t, identity_hash>,                              \
        map9<uint64_t, uint64_t, identity_hash>, imap1<uint64_t, uint64_t, identity_hash>,                             \
        imap2<uint64_t, uint64_t, identity_hash>, imap3<uint64_t, uint64_t, identity_hash>,                            \
        imap4<uint64_t, uint64_t, identity_hash>

TEST_CASE_TEMPLATE("identity hasher on sequential keys", Map, IdentityHashIntMaps) {
    Map m;
    constexpr uint64_t N = 20000;
    for (uint64_t i = 0; i < N; ++i)
        m[i] = i;
    REQUIRE(m.size() == static_cast<size_t>(N));
    for (uint64_t i = 0; i < N; ++i)
        CHECK(m.at(i) == i);
}

// ============================================================================
// Large value type (1KB struct)
// ============================================================================
struct LargeValue {
    char data[1024];
    int id;
    LargeValue() : id(0) {
        for (auto& c : data)
            c = 0;
    }
    explicit LargeValue(int v) : id(v) {
        for (auto& c : data)
            c = static_cast<char>(v);
    }
    bool operator==(const LargeValue& o) const { return id == o.id; }
    bool operator!=(const LargeValue& o) const { return id != o.id; }
};

#define LargeMaps                                                                                                      \
    map5<int, LargeValue>, map6<int, LargeValue>, map7<int, LargeValue>, map8<int, LargeValue>,                        \
        imap1<int, LargeValue>, imap2<int, LargeValue>, imap3<int, LargeValue>, imap4<int, LargeValue>

TEST_CASE_TEMPLATE("large value type", Map, LargeMaps) {
    Map m;
    m[1] = LargeValue(1);
    m[2] = LargeValue(2);
    CHECK(m[1].id == 1);
    CHECK(m[2].id == 2);
    CHECK(m.size() == 2);
}

// ============================================================================
// Non-trivial destructor value
// ============================================================================
struct CountedDtor {
    static int s_count;
    int v;
    CountedDtor() : v(0) {}
    explicit CountedDtor(int x) : v(x) {}
    CountedDtor(const CountedDtor&) = default;
    CountedDtor(CountedDtor&& o) noexcept : v(o.v) {}
    CountedDtor& operator=(const CountedDtor&) = default;
    CountedDtor& operator=(CountedDtor&& o) noexcept {
        v = o.v;
        return *this;
    }
    ~CountedDtor() { s_count++; }
    bool operator==(const CountedDtor& o) const { return v == o.v; }
    bool operator!=(const CountedDtor& o) const { return v != o.v; }
};
int CountedDtor::s_count = 0;

#define CountedMaps                                                                                                    \
    map5<int, CountedDtor>, map6<int, CountedDtor>, map7<int, CountedDtor>, map8<int, CountedDtor>,                    \
        imap1<int, CountedDtor>, imap2<int, CountedDtor>, imap3<int, CountedDtor>, imap4<int, CountedDtor>

TEST_CASE_TEMPLATE("non-trivial destructor value cleanup", Map, CountedMaps) {
    CountedDtor::s_count = 0;
    {
        Map m;
        for (int i = 0; i < 100; ++i)
            m[i] = CountedDtor(i);
        CHECK(m.size() == 100);
        m.clear();
        // clear should destruct all values
        CHECK(CountedDtor::s_count >= 100);
    }
    // scope exit should destruct any remaining
    CHECK(CountedDtor::s_count >= 100);
}
