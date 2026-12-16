// unit/test_hashset.cpp
// HashSet API coverage for all 6 set implementations (emhash2/3/4/8 + emihset2/3).
// Covers: insert/find/erase/_erase/contains/count, iteration, copy/move, reserve/clear,
//         range ctor, insert range, insert_unique, merge, erase_if, shrink_to_fit.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "common/maps.hpp"
#include "common/utilities.hpp"
#include "common/trackers.hpp"

#include <vector>
#include <algorithm>

// ============================================================================
// Universal API: insert / find / erase / contains / count (all 5 sets)
// ============================================================================
TEST_CASE_TEMPLATE("set insert + find + contains + count", Set, AllIntSets) {
    Set s;
    CHECK(s.empty());
    CHECK(s.size() == 0);

    auto r1 = s.insert(1);
    CHECK(r1.second);
    auto r2 = s.insert(1);
    CHECK(!r2.second);

    s.insert(2);
    s.insert(3);
    CHECK(s.size() == 3);

    CHECK(s.contains(1));
    CHECK(s.contains(2));
    CHECK(!s.contains(99));

    CHECK(s.count(1) == 1);
    CHECK(s.count(99) == 0);

    CHECK(s.find(1) != s.end());
    CHECK(s.find(99) == s.end());
}

TEST_CASE_TEMPLATE("set erase by key and iterator", Set, AllIntSets) {
    Set s;
    for (int i = 0; i < 10; ++i)
        s.insert(i);
    CHECK(s.size() == 10);

    CHECK(s.erase(5) == 1);
    CHECK(!s.contains(5));
    CHECK(s.erase(99) == 0);
    CHECK(s.size() == 9);

    auto it = s.find(3);
    CHECK(it != s.end());
    s.erase(it);
    CHECK(!s.contains(3));
    CHECK(s.size() == 8);
}

// _erase: void-returning fast erase by iterator (all sets except emhash3; the
// raw-bucket form _erase(size_t) is private — pinned by test_api_contract.cpp)
TEST_CASE_TEMPLATE("set _erase fast void erase by iterator", Set, ExtendedIntSets) {
    Set s;
    for (int i = 0; i < 20; ++i)
        s.insert(i);

    for (int i = 0; i < 20; i += 2) {
        auto it = s.find(i);
        REQUIRE(it != s.end());
        s._erase(it);
    }

    CHECK(s.size() == 10);
    for (int i = 0; i < 20; ++i) {
        if (i % 2 == 0)
            CHECK_FALSE(s.contains(i));
        else
            CHECK(s.contains(i));
    }
}

// Range constructor: emhash2/8 + emilib2/3 (emhash4 lacks a range ctor;
// emilib2's was added in the 2026-10 API audit)
TEST_CASE_TEMPLATE("set range constructor", Set, set2<int>, set8<int>, iset2<int>, iset3<int>) {
    std::vector<int> src{1, 2, 3, 2, 1};
    Set s(src.begin(), src.end());
    CHECK(s.size() == 3);
    CHECK(s.contains(1));
    CHECK(s.contains(2));
    CHECK(s.contains(3));
}

// insert(first, last): emhash4/8 + emilib3 (emhash2/emilib2 sets lack this overload;
// emilib3's is SFINAE-constrained to real iterators)
TEST_CASE_TEMPLATE("set insert range", Set, set4<int>, set8<int>, iset3<int>) {
    std::vector<int> src{10, 20, 30, 20};
    Set s;
    s.insert(src.begin(), src.end());
    CHECK(s.size() == 3);
    CHECK(s.contains(10));
    CHECK(s.contains(30));
}

TEST_CASE_TEMPLATE("set emplace returns pair", Set, AllIntSets) {
    Set s;
    auto r = s.emplace(42);
    CHECK(r.second);
    CHECK(s.contains(42));
    auto r2 = s.emplace(42);
    CHECK(!r2.second);
}

// ============================================================================
// Iteration (all 5 sets)
// ============================================================================
TEST_CASE_TEMPLATE("set iteration visits all keys", Set, AllIntSets) {
    Set s;
    for (int i = 0; i < 100; ++i)
        s.insert(i);

    int count = 0;
    std::vector<bool> found(100, false);
    for (auto key : s) {
        if (key >= 0 && key < 100)
            found[key] = true;
        ++count;
    }
    CHECK(count == 100);
    for (int i = 0; i < 100; ++i)
        CHECK(found[i]);
}

TEST_CASE_TEMPLATE("set empty iteration begin==end", Set, AllIntSets) {
    Set s;
    CHECK(s.begin() == s.end());
    int count = 0;
    for (auto k : s) {
        (void)k;
        ++count;
    }
    CHECK(count == 0);
}

// ============================================================================
// Copy / move semantics (all 5 sets)
// ============================================================================
TEST_CASE_TEMPLATE("set copy ctor and assign", Set, AllIntSets) {
    Set s;
    for (int i = 0; i < 50; ++i)
        s.insert(i);

    Set s2(s);
    CHECK(s2.size() == 50);
    CHECK(s2.contains(25));

    Set s3;
    s3 = s;
    CHECK(s3.size() == 50);
    CHECK(s3.contains(10));

    // Modify copy should not affect original
    s3.insert(999);
    CHECK(!s.contains(999));
    CHECK(s3.contains(999));
}

TEST_CASE_TEMPLATE("set move ctor and assign", Set, AllIntSets) {
    Set s;
    for (int i = 0; i < 50; ++i)
        s.insert(i);

    Set s2(std::move(s));
    CHECK(s2.size() == 50);
    CHECK(s2.contains(25));

    Set s3;
    s3 = std::move(s2);
    CHECK(s3.size() == 50);
    CHECK(s3.contains(25));
}

TEST_CASE_TEMPLATE("set swap", Set, AllIntSets) {
    Set a;
    Set b;
    for (int i = 0; i < 10; ++i)
        a.insert(i);
    for (int i = 100; i < 110; ++i)
        b.insert(i);

    a.swap(b);
    CHECK(a.size() == 10);
    CHECK(b.size() == 10);
    CHECK(a.contains(105));
    CHECK(b.contains(5));
}

// ============================================================================
// Reserve / clear / reuse (all 5 sets)
// ============================================================================
TEST_CASE_TEMPLATE("set reserve and clear", Set, AllIntSets) {
    Set s;
    s.reserve(500);

    for (int i = 0; i < 200; ++i)
        s.insert(i);
    CHECK(s.size() == 200);

    s.clear();
    CHECK(s.empty());

    // Reuse after clear
    for (int i = 0; i < 50; ++i)
        s.insert(i + 1000);
    CHECK(s.size() == 50);
    CHECK(s.contains(1049));
}

TEST_CASE_TEMPLATE("set load factor and bucket count", Set, AllIntSets) {
    Set s;
    s.reserve(100);
    for (int i = 0; i < 80; ++i)
        s.insert(i);

    CHECK(s.bucket_count() > 0);
    float max_lf = s.max_load_factor();
    CHECK(max_lf > 0.0F);
    float lf = s.load_factor();
    CHECK(lf > 0.0F);
    CHECK(lf <= max_lf);
}

// ============================================================================
// Extended API: insert_unique, merge, erase_if, shrink_to_fit
// ============================================================================
TEST_CASE_TEMPLATE("set insert_unique", Set, AllIntSets) {
    Set s;
    s.insert(1);
    s.insert(2);

    s.insert_unique(3);
    s.insert_unique(4);
    CHECK(s.size() == 4);
    CHECK(s.contains(3));
    CHECK(s.contains(4));
}

TEST_CASE_TEMPLATE("set merge", Set, ExtendedIntSets) {
    Set a;
    Set b;
    for (int i = 0; i < 20; ++i)
        a.insert(i);
    for (int i = 10; i < 30; ++i)
        b.insert(i);

    a.merge(b);
    // a should now contain 0..29
    CHECK(a.size() == 30);
    for (int i = 0; i < 30; ++i)
        CHECK(a.contains(i));
}

TEST_CASE_TEMPLATE("set merge empty dst", Set, ExtendedIntSets) {
    // Coverage: merge on empty set triggers *this = std::move(rhs)
    Set a; // empty
    Set b;
    for (int i = 0; i < 20; ++i)
        b.insert(i);
    CHECK(a.empty());
    CHECK(b.size() == 20);

    a.merge(b);
    CHECK(a.size() == 20);
    CHECK(b.empty()); // b was moved
    for (int i = 0; i < 20; ++i)
        CHECK(a.contains(i));
}

TEST_CASE_TEMPLATE("set copy from empty", Set, AllIntSets) {
    // Coverage: copy/clone from empty source triggers clear() or equivalent
    Set a;
    for (int i = 0; i < 10; ++i)
        a.insert(i);
    CHECK(a.size() == 10);

    Set b; // empty
    a = b; // copy from empty
    CHECK(a.empty());
    CHECK(b.empty());
}

TEST_CASE_TEMPLATE("set erase_if", Set, ExtendedIntSets) {
    Set s;
    for (int i = 0; i < 100; ++i)
        s.insert(i);

    auto erased = s.erase_if([](int v) { return v % 2 == 0; });
    CHECK(erased == 50);
    CHECK(s.size() == 50);
    for (int i = 0; i < 100; ++i) {
        if (i % 2 == 0)
            CHECK(!s.contains(i));
        else
            CHECK(s.contains(i));
    }
}

// try_get is only available on emilib sets (emhash sets lack this API)
#define TryGetIntSets iset2<int>, iset3<int>

TEST_CASE_TEMPLATE("set try_get returns pointer or nullptr", Set, TryGetIntSets) {
    Set s;
    s.insert(1);
    s.insert(2);
    s.insert(3);

    // existing key -> pointer to key
    auto* p = s.try_get(1);
    REQUIRE(p != nullptr);
    CHECK(*p == 1);

    // missing key -> nullptr
    auto* p2 = s.try_get(999);
    CHECK(p2 == nullptr);

    // const version
    const auto& cs = s;
    const auto* cp = cs.try_get(2);
    REQUIRE(cp != nullptr);
    CHECK(*cp == 2);

    const auto* cp2 = cs.try_get(999);
    CHECK(cp2 == nullptr);
}

#define TryGetStringSets iset2<std::string>, iset3<std::string>

TEST_CASE_TEMPLATE("set try_get with string keys", Set, TryGetStringSets) {
    Set s;
    s.insert("hello");
    s.insert("world");

    auto* p = s.try_get("hello");
    REQUIRE(p != nullptr);
    CHECK(*p == "hello");

    auto* p2 = s.try_get("nonexistent");
    CHECK(p2 == nullptr);
}

TEST_CASE_TEMPLATE("set shrink_to_fit", Set, ExtendedIntSets) {
    Set s;
    for (int i = 0; i < 1000; ++i)
        s.insert(i);
    for (int i = 0; i < 900; ++i)
        s.erase(i);

    auto bc_before = s.bucket_count();
    s.shrink_to_fit();
    CHECK(s.bucket_count() <= bc_before);
    CHECK(s.size() == 100);
    for (int i = 900; i < 1000; ++i)
        CHECK(s.contains(i));
}

// emhash3's bucket storage uses raw aligned memory and constructs keys only
// while a slot is live. Exercise the non-trivial-key lifetime and single-pass
// rehash paths explicitly: string tests cover lookup, this covers destruction
// balance across erase/rehash/copy/move/clear.
TEST_CASE("emhash3: non-trivial key lifetime across rehash and copy/move") {
    using Set3 = emhash3::HashSet<LeakTracker>;
    LeakTracker::reset();
    {
        Set3 s;
        for (int i = 0; i < 500; ++i)
            CHECK(s.insert(LeakTracker("key_" + std::to_string(i))).second);
        CHECK(s.size() == 500);
        CHECK(LeakTracker::s_alive == 500);

        for (int i = 0; i < 500; i += 2)
            CHECK(s.erase(LeakTracker("key_" + std::to_string(i))) == 1);
        CHECK(s.size() == 250);

        s.rehash(4096);
        for (int i = 1; i < 500; i += 2)
            REQUIRE(s.contains(LeakTracker("key_" + std::to_string(i))));

        Set3 copy(s);
        CHECK(copy.size() == s.size());
        Set3 moved(std::move(copy));
        CHECK(moved.size() == 250);

        moved.clear();
        CHECK(moved.empty());
        // `s` still owns its 250 live keys here; full-balance is checked
        // after every set has been destroyed below.
        CHECK(LeakTracker::s_alive == 250);
    }
    CHECK(LeakTracker::clean());
}
