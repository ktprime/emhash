// unit/test_copy_move.cpp
// Copy/move semantics: copy ctor, move ctor, copy assign, move assign,
// self-assignment, swap. Consolidates the 5 places this was previously
// duplicated (test_all_maps, test_string_key_leak, test_lifecycle_audit,
// debug_all_maps, test_sanitizer_aggregate).
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "common/maps.hpp"
#include "common/utilities.hpp"

#include <new>
#include <type_traits>

#include "emhash/lru_size.hpp"
#include "emhash/lru_time.hpp"
#include "emilib/emihmap1m.hpp"

TEST_CASE_TEMPLATE("copy constructor deep copy", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    for (int i = 0; i < 100; ++i)
        m[make_kv<K>(i)] = make_kv<V>(i * 10);

    Map m2(m);
    CHECK(m2.size() == m.size());
    CHECK(m2[make_kv<K>(50)] == make_kv<V>(500));

    // modifying copy does not affect original
    m2[make_kv<K>(0)] = make_kv<V>(-1);
    CHECK(m[make_kv<K>(0)] == make_kv<V>(0));
}

TEST_CASE_TEMPLATE("copy assignment", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    for (int i = 0; i < 50; ++i)
        m[make_kv<K>(i)] = make_kv<V>(i);

    Map m2;
    m2[make_kv<K>(999)] = make_kv<V>(1);
    m2 = m;
    CHECK(m2.size() == m.size());
    CHECK(m2[make_kv<K>(10)] == make_kv<V>(10));
    CHECK_FALSE(m2.contains(make_kv<K>(999))); // old content replaced
}

TEST_CASE_TEMPLATE("move constructor", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    for (int i = 0; i < 100; ++i)
        m[make_kv<K>(i)] = make_kv<V>(i * 10);

    Map m2(std::move(m));
    CHECK(m2.size() == 100);
    CHECK(m2[make_kv<K>(25)] == make_kv<V>(250));
}

TEST_CASE_TEMPLATE("move assignment", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    for (int i = 0; i < 80; ++i)
        m[make_kv<K>(i)] = make_kv<V>(i);

    Map m2;
    m2[make_kv<K>(999)] = make_kv<V>(1);
    m2 = std::move(m);
    CHECK(m2.size() == 80);
    CHECK_FALSE(m2.contains(make_kv<K>(999)));
    CHECK(m2[make_kv<K>(40)] == make_kv<V>(40));
}

TEST_CASE_TEMPLATE("self assignment", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    for (int i = 0; i < 20; ++i)
        m[make_kv<K>(i)] = make_kv<V>(i);

    Map& ref = m;
    m = ref; // copy self-assign
    CHECK(m.size() == 20);
    CHECK(m[make_kv<K>(10)] == make_kv<V>(10));

    m = std::move(ref); // move self-assign (should be safe)
    CHECK(m.size() == 20);
    CHECK(m[make_kv<K>(10)] == make_kv<V>(10));
}

TEST_CASE_TEMPLATE("swap member", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map a;
    Map b;
    for (int i = 0; i < 30; ++i)
        a[make_kv<K>(i)] = make_kv<V>(i);
    b[make_kv<K>(777)] = make_kv<V>(7);

    a.swap(b);
    CHECK(a.size() == 1);
    CHECK(b.size() == 30);
    CHECK(a[make_kv<K>(777)] == make_kv<V>(7));
    CHECK(b[make_kv<K>(15)] == make_kv<V>(15));
}

TEST_CASE_TEMPLATE("copy of empty map", Map, AllIntMaps) {
    Map m;
    Map m2(m);
    CHECK(m2.empty());
    Map m3 = std::move(m2);
    CHECK(m3.empty());
}

TEST_CASE_TEMPLATE("chained copy assign", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map a;
    Map b;
    Map c;
    for (int i = 0; i < 10; ++i)
        a[make_kv<K>(i)] = make_kv<V>(i);
    b = c = a;
    CHECK(b.size() == 10);
    CHECK(c.size() == 10);
    CHECK(b[make_kv<K>(5)] == make_kv<V>(5));
    CHECK(c[make_kv<K>(5)] == make_kv<V>(5));
}

namespace {
struct AllocStats {
    int allocs[2] = {0, 0};
    int deallocs[2] = {0, 0};
};

template <class T> struct TaggedAlloc {
    using value_type = T;
    using propagate_on_container_copy_assignment = std::false_type;
    using propagate_on_container_move_assignment = std::false_type;
    using propagate_on_container_swap = std::false_type;
    using is_always_equal = std::false_type;
    template <class U> struct rebind {
        using other = TaggedAlloc<U>;
    };

    int tag;
    AllocStats* stats;

    TaggedAlloc(int t, AllocStats* s) : tag(t), stats(s) {}
    template <class U> TaggedAlloc(const TaggedAlloc<U>& o) : tag(o.tag), stats(o.stats) {}

    T* allocate(std::size_t n) {
        ++stats->allocs[tag - 1];
        return static_cast<T*>(::operator new(n * sizeof(T)));
    }
    void deallocate(T* p, std::size_t) noexcept {
        ++stats->deallocs[tag - 1];
        ::operator delete(p);
    }
    template <class U> bool operator==(const TaggedAlloc<U>& o) const noexcept {
        return tag == o.tag && stats == o.stats;
    }
    template <class U> bool operator!=(const TaggedAlloc<U>& o) const noexcept { return !(*this == o); }
};
} // namespace

TEST_CASE("emhash9 move assignment respects non-propagating allocator") {
    using TAlloc = TaggedAlloc<std::pair<const int, int>>;
    using TMap = emhash9::HashMap<int, int, std::hash<int>, std::equal_to<int>, TAlloc>;
    AllocStats stats;
    {
        TMap a(TAlloc(1, &stats));
        TMap b(TAlloc(2, &stats));
        for (int i = 0; i < 100; ++i)
            b.try_emplace(i, i);

        a = std::move(b);
        CHECK(a.get_allocator().tag == 1);
        CHECK(a.size() == 100);
        CHECK(b.size() == 0);
        auto it = a.find(42);
        REQUIRE(it != a.end());
        CHECK(it->second == 42);
    }
    CHECK(stats.allocs[0] == stats.deallocs[0]);
    CHECK(stats.allocs[1] == stats.deallocs[1]);
}

namespace {
template <class Map> void check_map_move_assignment_allocator() {
    using Alloc = typename Map::allocator_type;
    AllocStats stats;
    {
        Map a(Alloc(1, &stats));
        Map b(Alloc(2, &stats));
        for (int i = 0; i < 64; ++i)
            (void)b.emplace(i, i * 3);

        a = std::move(b);
        CHECK(a.get_allocator().tag == 1);
        CHECK(a.size() == 64);
        auto it = a.find(42);
        REQUIRE(it != a.end());
        CHECK(it->second == 126);

        // Moved-from table stays valid and reusable.
        CHECK(b.empty());
        CHECK(b.find(42) == b.end());
        (void)b.emplace(7, 7);
        CHECK(b.size() == 1);

        // Also check reuse after moving through the move constructor.
        Map moved(std::move(a));
        CHECK(moved.size() == 64);
        CHECK(a.empty());
        for (int i = 0; i < 40; ++i)
            (void)a.emplace(1000 + i, i);
        CHECK(a.size() == 40);
    }
    CHECK(stats.allocs[0] == stats.deallocs[0]);
    CHECK(stats.allocs[1] == stats.deallocs[1]);
}

template <class Map> void check_map_alloc_extended_move() {
    using Alloc = typename Map::allocator_type;
    AllocStats stats;
    {
        Map a(Alloc(1, &stats));
        for (int i = 0; i < 32; ++i)
            (void)a.emplace(i, i);

        // Equal allocator: storage is adopted.
        Map same(std::move(a), Alloc(1, &stats));
        CHECK(same.get_allocator().tag == 1);
        CHECK(same.size() == 32);
        CHECK(a.empty());

        // Different allocator: elements are moved into the requested allocator.
        Map diff(std::move(same), Alloc(2, &stats));
        CHECK(diff.get_allocator().tag == 2);
        CHECK(diff.size() == 32);
        CHECK(diff.at(5) == 5);
        CHECK(same.empty());
        CHECK(same.find(5) == same.end());
        (void)same.emplace(9, 9);
        CHECK(same.size() == 1);
        (void)diff.emplace(99, 99);
        CHECK(diff.size() == 33);
    }
    CHECK(stats.allocs[0] == stats.deallocs[0]);
    CHECK(stats.allocs[1] == stats.deallocs[1]);
}

template <class Set> void check_set_move_assignment_allocator() {
    using Alloc = typename Set::allocator_type;
    AllocStats stats;
    {
        Set a(Alloc(1, &stats));
        Set b(Alloc(2, &stats));
        for (int i = 0; i < 64; ++i)
            b.insert(i);

        a = std::move(b);
        CHECK(a.get_allocator().tag == 1);
        CHECK(a.size() == 64);
        CHECK(a.find(42) != a.end());

        CHECK(b.empty());
        CHECK(b.find(42) == b.end());
        b.insert(7);
        CHECK(b.size() == 1);

        Set moved(std::move(a));
        CHECK(moved.size() == 64);
        CHECK(a.empty());
        for (int i = 0; i < 40; ++i)
            a.insert(1000 + i);
        CHECK(a.size() == 40);
    }
    CHECK(stats.allocs[0] == stats.deallocs[0]);
    CHECK(stats.allocs[1] == stats.deallocs[1]);
}

template <class Set> void check_set_alloc_extended_move() {
    using Alloc = typename Set::allocator_type;
    AllocStats stats;
    {
        Set a(Alloc(1, &stats));
        for (int i = 0; i < 32; ++i)
            a.insert(i);

        Set same(std::move(a), Alloc(1, &stats));
        CHECK(same.get_allocator().tag == 1);
        CHECK(same.size() == 32);
        CHECK(same.find(5) != same.end());
        CHECK(a.empty());

        Set diff(std::move(same), Alloc(2, &stats));
        CHECK(diff.get_allocator().tag == 2);
        CHECK(diff.size() == 32);
        CHECK(diff.find(5) != diff.end());
        CHECK(same.empty());
        CHECK(same.find(5) == same.end());
        same.insert(9);
        CHECK(same.size() == 1);
        diff.insert(99);
        CHECK(diff.size() == 33);
    }
    CHECK(stats.allocs[0] == stats.deallocs[0]);
    CHECK(stats.allocs[1] == stats.deallocs[1]);
}
} // namespace

TEST_CASE("emhash5/6/7/8/9 move assignment respects non-propagating allocator") {
    using Alloc = TaggedAlloc<std::pair<int, int>>;
    check_map_move_assignment_allocator<emhash5::HashMap<int, int, std::hash<int>, std::equal_to<int>, Alloc>>();
    check_map_move_assignment_allocator<emhash6::HashMap<int, int, std::hash<int>, std::equal_to<int>, Alloc>>();
    check_map_move_assignment_allocator<emhash7::HashMap<int, int, std::hash<int>, std::equal_to<int>, Alloc>>();
    check_map_move_assignment_allocator<emhash8::HashMap<int, int, std::hash<int>, std::equal_to<int>, Alloc>>();
    using Alloc9 = TaggedAlloc<std::pair<const int, int>>;
    check_map_move_assignment_allocator<emhash9::HashMap<int, int, std::hash<int>, std::equal_to<int>, Alloc9>>();
}

TEST_CASE("emhash2/3/4/8 set move assignment respects non-propagating allocator") {
    using Alloc = TaggedAlloc<int>;
    check_set_move_assignment_allocator<emhash2::HashSet<int, std::hash<int>, std::equal_to<int>, Alloc>>();
    check_set_move_assignment_allocator<emhash3::HashSet<int, std::hash<int>, std::equal_to<int>, Alloc>>();
    check_set_move_assignment_allocator<emhash4::HashSet<int, std::hash<int>, std::equal_to<int>, Alloc>>();
    check_set_move_assignment_allocator<emhash8::HashSet<int, std::hash<int>, std::equal_to<int>, Alloc>>();
}

TEST_CASE("allocator-extended move constructors honor requested allocator") {
    using MapAlloc = TaggedAlloc<std::pair<int, int>>;
    check_map_alloc_extended_move<emhash8::HashMap<int, int, std::hash<int>, std::equal_to<int>, MapAlloc>>();

    using SetAlloc = TaggedAlloc<int>;
    check_set_alloc_extended_move<emhash2::HashSet<int, std::hash<int>, std::equal_to<int>, SetAlloc>>();
    check_set_alloc_extended_move<emhash3::HashSet<int, std::hash<int>, std::equal_to<int>, SetAlloc>>();
    check_set_alloc_extended_move<emhash4::HashSet<int, std::hash<int>, std::equal_to<int>, SetAlloc>>();
    check_set_alloc_extended_move<emhash8::HashSet<int, std::hash<int>, std::equal_to<int>, SetAlloc>>();
}

namespace {
struct StatefulEq {
    static int next_tag;
    int tag;
    StatefulEq() : tag(next_tag) {}
    bool operator()(int a, int b) const { return a == b; }
};
int StatefulEq::next_tag = 0;

template <class Set> void check_eq_copy_set() {
    StatefulEq::next_tag = 7;
    Set src;
    for (int i = 0; i < 16; ++i)
        src.insert(i);
    CHECK(src.key_eq().tag == 7);

    StatefulEq::next_tag = 0;
    Set copy(src);
    CHECK(copy.key_eq().tag == 7);
    CHECK(copy.size() == 16);

    Set assigned;
    CHECK(assigned.key_eq().tag == 0);
    assigned = src;
    CHECK(assigned.key_eq().tag == 7);
    CHECK(assigned.size() == 16);
    StatefulEq::next_tag = 0;
}

template <class Map> void check_eq_copy_map() {
    StatefulEq::next_tag = 7;
    Map src;
    for (int i = 0; i < 16; ++i)
        (void)src.emplace(i, i);
    CHECK(src.key_eq().tag == 7);

    StatefulEq::next_tag = 0;
    Map copy(src);
    CHECK(copy.key_eq().tag == 7);
    CHECK(copy.size() == 16);

    Map assigned;
    CHECK(assigned.key_eq().tag == 0);
    assigned = src;
    CHECK(assigned.key_eq().tag == 7);
    CHECK(assigned.size() == 16);
    StatefulEq::next_tag = 0;
}
} // namespace

TEST_CASE("key_equal is preserved by copy construction and copy assignment") {
    using Eq = StatefulEq;
    check_eq_copy_set<emhash2::HashSet<int, std::hash<int>, Eq>>();
    check_eq_copy_set<emhash3::HashSet<int, std::hash<int>, Eq>>();
    check_eq_copy_set<emhash4::HashSet<int, std::hash<int>, Eq>>();
    check_eq_copy_set<emhash8::HashSet<int, std::hash<int>, Eq>>();
    check_eq_copy_map<emhash5::HashMap<int, int, std::hash<int>, Eq>>();
    check_eq_copy_map<emhash6::HashMap<int, int, std::hash<int>, Eq>>();
    check_eq_copy_map<emhash7::HashMap<int, int, std::hash<int>, Eq>>();
    check_eq_copy_map<emhash8::HashMap<int, int, std::hash<int>, Eq>>();
    check_eq_copy_map<emhash9::HashMap<int, int, std::hash<int>, Eq>>();
}
