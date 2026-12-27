// unit/test_api_coverage.cpp
// Coverage gap filler: tests APIs that were previously untested.
// Covers:
//   - operator==/!= (container equality)
//   - at() returns mapped value
//   - initializer_list / range ctor + insert overloads
//   - custom key type with custom hash
//   - int->std::string value type (all 7 impls)
//   - erase by range (first, last)
//   - emplace_hint / equal_range
//   - non-default-constructible value (emplace/try_emplace correctness)
//   - try_emplace with zero/multiple mapped-value ctor args (issue #104)
//   - INT_MAX / SIZE_MAX key boundaries
//   - non-member swap (ADL)
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "common/maps.hpp"
#include "common/utilities.hpp"

#include <memory>
#include <limits>
#include <string>
#include <vector>
#include <stdexcept>
#include <utility>
#include <type_traits>

// ============================================================================
// 1. operator== / operator!= (container equality)
// ============================================================================
TEST_CASE_TEMPLATE("operator== and != basic equality", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map a;
    Map b;
    CHECK(a == b);
    CHECK_FALSE(a != b);

    a[make_kv<K>(1)] = make_kv<V>(10);
    CHECK(a != b);
    CHECK_FALSE(a == b);

    b[make_kv<K>(1)] = make_kv<V>(10);
    CHECK(a == b);

    // different value -> not equal
    b[make_kv<K>(1)] = make_kv<V>(99);
    CHECK(a != b);

    // different key set, same size -> not equal
    Map c;
    Map d;
    c[make_kv<K>(1)] = make_kv<V>(1);
    c[make_kv<K>(2)] = make_kv<V>(2);
    d[make_kv<K>(1)] = make_kv<V>(1);
    d[make_kv<K>(3)] = make_kv<V>(2);
    CHECK(c != d);
}

TEST_CASE_TEMPLATE("operator== different insertion order", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    // Equal maps must compare equal regardless of insertion order.
    Map a;
    Map b;
    for (int i = 0; i < 50; ++i)
        a[make_kv<K>(i)] = make_kv<V>(i * 2);
    for (int i = 49; i >= 0; --i)
        b[make_kv<K>(i)] = make_kv<V>(i * 2);
    CHECK(a == b);
}

// ============================================================================
// 2. initializer_list / range constructors + insert overloads
// ============================================================================
TEST_CASE_TEMPLATE("initializer_list constructor", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m{{make_kv<K>(1), make_kv<V>(10)}, {make_kv<K>(2), make_kv<V>(20)}, {make_kv<K>(3), make_kv<V>(30)}};
    CHECK(m.size() == 3);
    CHECK(m.at(make_kv<K>(2)) == make_kv<V>(20));
}

TEST_CASE_TEMPLATE("range constructor from vector", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    std::vector<std::pair<K, V>> src{
        {make_kv<K>(1), make_kv<V>(10)}, {make_kv<K>(2), make_kv<V>(20)}, {make_kv<K>(3), make_kv<V>(30)}};
    Map m(src.begin(), src.end());
    CHECK(m.size() == 3);
    CHECK(m.contains(make_kv<K>(3)));
}

TEST_CASE_TEMPLATE("insert range", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    std::vector<std::pair<K, V>> src{
        {make_kv<K>(10), make_kv<V>(100)}, {make_kv<K>(20), make_kv<V>(200)}, {make_kv<K>(30), make_kv<V>(300)}};
    Map m;
    m.insert(src.begin(), src.end());
    CHECK(m.size() == 3);
    CHECK(m.at(make_kv<K>(20)) == make_kv<V>(200));
}

TEST_CASE_TEMPLATE("insert initializer_list", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    m.insert({{make_kv<K>(100), make_kv<V>(1)}, {make_kv<K>(200), make_kv<V>(2)}});
    CHECK(m.size() == 2);
    CHECK(m.contains(make_kv<K>(200)));
}

// ============================================================================
// 4. Custom key type with custom hash
// ============================================================================
struct Point2D {
    int x, y;
    bool operator==(const Point2D& o) const { return x == o.x && y == o.y; }
};

struct PointHash {
    size_t operator()(const Point2D& p) const { return static_cast<size_t>(static_cast<uint64_t>(p.x) * 31 + p.y); }
};

// Only emhash5/8 support custom hasher via alias template
TEST_CASE("custom key type with custom hash (emhash5/8)") {
    using PM = emhash5::HashMap<Point2D, int, PointHash>;
    PM m;
    m[{1, 2}] = 10;
    m[{3, 4}] = 20;
    m[{1, 2}] = 99; // overwrite

    CHECK(m.size() == 2);
    CHECK(m.at({1, 2}) == 99);
    CHECK(m.contains({3, 4}));

    auto it = m.find({1, 2});
    CHECK(it != m.end());
    CHECK(it->second == 99);

    m.erase({3, 4});
    CHECK_FALSE(m.contains({3, 4}));
    CHECK(m.size() == 1);
}

// ============================================================================
// 5. int -> std::string value type (all 7 impls)
// ============================================================================
#define IntStrMaps                                                                                                     \
    map5<int, std::string>, map6<int, std::string>, map7<int, std::string>, map8<int, std::string>,                    \
        imap1<int, std::string>, imap2<int, std::string>, imap3<int, std::string>

TEST_CASE_TEMPLATE("int->string value CRUD", Map, IntStrMaps) {
    Map m;
    m[1] = "hello";
    m[2] = "world";
    m[3] = std::string(64, 'x'); // long string (out of SSO buffer)

    CHECK(m.size() == 3);
    CHECK(m.at(1) == "hello");
    CHECK(m.at(3) == std::string(64, 'x'));

    // overwrite
    m[1] = "HELLO";
    CHECK(m.at(1) == "HELLO");

    // erase
    m.erase(2);
    CHECK_FALSE(m.contains(2));
    CHECK(m.size() == 2);

    // iteration
    size_t count = 0;
    for (auto it = m.begin(); it != m.end(); ++it) {
        CHECK_FALSE(it->second.empty());
        ++count;
    }
    CHECK(count == 2);
}

TEST_CASE_TEMPLATE("int->string copy and move", Map, IntStrMaps) {
    Map m;
    for (int i = 0; i < 100; ++i)
        m[i] = std::string("val") + std::to_string(i);

    Map copy = m;
    CHECK(copy.size() == 100);
    CHECK(copy.at(50) == m.at(50));

    Map moved = std::move(m);
    CHECK(moved.size() == 100);
    CHECK(moved.at(50) == "val50");
}

// ============================================================================
// 6. erase by range (first, last) — only map8 + emilib1/2/3 support this overload
// ============================================================================
TEST_CASE_TEMPLATE("erase range", Map, map8<int, int>, imap1<int, int>, imap2<int, int>, imap3<int, int>) {
    using K = typename Map::key_type;
    Map m;
    for (int i = 0; i < 20; ++i)
        m[make_kv<K>(i)] = i;

    // erase first 5 elements via iterator range (use const_iterator for portability)
    const Map& cm = m;
    auto first = cm.begin();
    auto last = first;
    for (int i = 0; i < 5; ++i)
        ++last;
    m.erase(first, last);

    CHECK(m.size() == 15);
}

// ============================================================================
// 7. emplace_hint (emhash5/8 only — emhash6/7 have ambiguous overloads, emilib lacks this)
// ============================================================================
TEST_CASE_TEMPLATE("emplace_hint", Map, map5<int, int>, map8<int, int>) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    m[make_kv<K>(1)] = make_kv<V>(10);

    auto hint = m.begin();
    auto r = m.emplace_hint(hint, make_kv<K>(2), make_kv<V>(20));
    CHECK(r != m.end());
    CHECK(m.size() == 2);
    CHECK(m.contains(make_kv<K>(2)));
}

// equal_range for emhash5-8. emhash6/7 used to declare the pair of overloads
// both const (every call ambiguous) and emhash8's body read a nonexistent
// iterator member plus had no const overload.
TEST_CASE_TEMPLATE("equal_range const and non-const", Map, map5<int, int>, map6<int, int>, map7<int, int>,
                   map8<int, int>) {
    Map m;
    for (int i = 0; i < 100; ++i)
        m[i] = i * 10;

    // non-const overload: mutable iterator pair covering exactly one element
    auto r = m.equal_range(7);
    static_assert(std::is_same<decltype(r.first), typename Map::iterator>::value, "iterator expected");
    REQUIRE(r.first != m.end());
    CHECK(r.first->first == 7);
    CHECK(r.first->second == 70);
    CHECK(r.second == std::next(r.first));

    // const overload: const_iterator pair
    const Map& cm = m;
    auto cr = cm.equal_range(7);
    static_assert(std::is_same<decltype(cr.first), typename Map::const_iterator>::value, "const_iterator expected");
    REQUIRE(cr.first != cm.end());
    CHECK(cr.first->second == 70);
    CHECK(cr.second == std::next(cr.first));

    // missing key: empty range [end(), end())
    auto miss = m.equal_range(100000);
    CHECK(miss.first == m.end());
    CHECK(miss.first == miss.second);
    auto cmiss = cm.equal_range(100000);
    CHECK(cmiss.first == cm.end());
    CHECK(cmiss.first == cmiss.second);
}

// Regression: shrink_to_fit used to size for the element count alone, leaving
// load_factor() above max_load_factor(), so the next operation rehashed again.
TEST_CASE_TEMPLATE("shrink_to_fit keeps load_factor within max_load_factor", Map, map5<int, int>, map6<int, int>,
                   map7<int, int>, map8<int, int>) {
    Map m;
    // sparse enough to pass the "already sparse" guard some impls have
    m.reserve(8000);
    for (int i = 0; i < 1000; ++i)
        m[i] = i;

    const auto grown = m.bucket_count();
    m.shrink_to_fit();
    CHECK(m.size() == 1000);
    CHECK(m.bucket_count() <= grown);
    CHECK(m.load_factor() <= m.max_load_factor());

    // neither an update of an existing key nor one more insertion may rehash
    const auto shrunk = m.bucket_count();
    m[3] = 12345;
    CHECK(m.bucket_count() == shrunk);
    CHECK(m.at(3) == 12345);
    m[5000] = 1;
    CHECK(m.bucket_count() == shrunk);
    CHECK(m.size() == 1001);

    // shrinking an emptied map then reusing it stays valid
    m.clear();
    m.shrink_to_fit();
    CHECK(m.empty());
    m[7] = 7;
    CHECK(m.size() == 1);
    CHECK(m.at(7) == 7);
}

// Regression: the predicate must travel with the table on copy/assignment
// (clone() only copies the bucket data).
struct CountingEqual {
    static inline int copies = 0;
    static inline int assigns = 0;
    CountingEqual() = default;
    CountingEqual(const CountingEqual&) noexcept { copies++; }
    CountingEqual& operator=(const CountingEqual&) noexcept {
        assigns++;
        return *this;
    }
    bool operator()(int a, int b) const { return a == b; }
};

template <class M> static void check_predicate_copied(const char* /*name*/) {
    M a;
    a[1] = 1;

    CountingEqual::copies = CountingEqual::assigns = 0;
    M b(a);
    CHECK(CountingEqual::copies >= 1);
    CHECK(b.size() == 1);
    CHECK(b.at(1) == 1);
    CHECK(b.contains(1));

    CountingEqual::copies = CountingEqual::assigns = 0;
    M c;
    c = a;
    CHECK(CountingEqual::assigns >= 1);
    CHECK(c.size() == 1);
    CHECK(c.at(1) == 1);
    CHECK(c.contains(1));
}

TEST_CASE("key_equal is copied on copy ctor and copy assignment (emhash5-8)") {
    check_predicate_copied<emhash5::HashMap<int, int, std::hash<int>, CountingEqual>>("emhash5");
    check_predicate_copied<emhash6::HashMap<int, int, std::hash<int>, CountingEqual>>("emhash6");
    check_predicate_copied<emhash7::HashMap<int, int, std::hash<int>, CountingEqual>>("emhash7");
    check_predicate_copied<emhash8::HashMap<int, int, std::hash<int>, CountingEqual>>("emhash8");
}

// ============================================================================
// 8. Non-default-constructible value (emplace/try_emplace correctness)
// ============================================================================
struct NoDefault {
    int v;
    explicit NoDefault(int x) : v(x) {}
    NoDefault() = delete;
    bool operator==(int o) const { return v == o; }
    bool operator==(const NoDefault& o) const { return v == o.v; }
};

TEST_CASE("emplace/try_emplace with non-default-constructible value (emhash5/8)") {
    using M5 = emhash5::HashMap<int, NoDefault>;
    using M8 = emhash8::HashMap<int, NoDefault>;

    M5 m5;
    m5.emplace(1, NoDefault(100));
    m5.try_emplace(2, 200);
    CHECK(m5.at(1).v == 100);
    CHECK(m5.at(2).v == 200);

    M8 m8;
    m8.emplace(1, NoDefault(100));
    m8.try_emplace(2, 200);
    CHECK(m8.at(1).v == 100);
    CHECK(m8.at(2).v == 200);
}

// ============================================================================
// 8b. try_emplace with zero / multiple mapped-value ctor args (issue #104)
// ============================================================================
struct MultiArg {
    int v;
    MultiArg() : v(0) {}
    explicit MultiArg(int x) : v(x) {}
    MultiArg(int x, int y) : v(x * 10 + y) {}
    bool operator==(const MultiArg& o) const { return v == o.v; }
};

TEST_CASE("try_emplace with zero/multiple value ctor args (issue #104)") {
    using M5 = emhash5::HashMap<int, MultiArg>;
    using M6 = emhash6::HashMap<int, MultiArg>;
    using M7 = emhash7::HashMap<int, MultiArg>;
    using M8 = emhash8::HashMap<int, MultiArg>;

    auto test_map = [](auto& m) {
        // zero mapped-value ctor args -> value-initialized
        auto [it0, ok0] = m.try_emplace(1);
        CHECK(ok0);
        CHECK(it0 != m.end());
        CHECK(it0->second == MultiArg());

        // one mapped-value arg (pre-existing fast path, unchanged)
        auto [it1, ok1] = m.try_emplace(2, 5);
        CHECK(ok1);
        CHECK(it1->second == MultiArg(5));

        // multiple mapped-value ctor args
        auto [it2, ok2] = m.try_emplace(3, 2, 3);
        CHECK(ok2);
        CHECK(it2->second == MultiArg(2, 3));

        // existing key: no overwrite on either key-forwarding overload
        int lkey = 1;
        auto [it3, ok3] = m.try_emplace(lkey, 9, 9);
        CHECK_FALSE(ok3);
        CHECK(it3->second == MultiArg());
        auto [it4, ok4] = m.try_emplace(1, 9, 9);
        CHECK_FALSE(ok4);
        CHECK(it4->second == MultiArg());
        CHECK(m.size() == 3);
    };

    M5 m5;
    test_map(m5);
    M6 m6;
    test_map(m6);
    M7 m7;
    test_map(m7);
    M8 m8;
    test_map(m8);
}

// ============================================================================
// 8c. try_emplace std-conformance: no value construction when key exists
// ============================================================================
struct CountedVal {
    inline static int ctor_count = 0;
    int v;
    CountedVal() : v(0) { ++ctor_count; }
    explicit CountedVal(int x) : v(x) { ++ctor_count; }
    CountedVal(int x, int y) : v(x * 10 + y) { ++ctor_count; }
    bool operator==(const CountedVal& o) const { return v == o.v; }
};

TEST_CASE("try_emplace does not construct value when key exists (issue #104 conformance)") {
    using M5 = emhash5::HashMap<int, CountedVal>;
    using M6 = emhash6::HashMap<int, CountedVal>;
    using M7 = emhash7::HashMap<int, CountedVal>;
    using M8 = emhash8::HashMap<int, CountedVal>;

    auto test_map = [](auto& m) {
        m.try_emplace(1, 5, 5);
        CHECK(m.at(1) == CountedVal(5, 5));

        // existing key + multiple args: no mapped-value ctor may run
        CountedVal::ctor_count = 0;
        auto [it1, ok1] = m.try_emplace(1, 9, 9);
        CHECK_FALSE(ok1);
        CHECK(CountedVal::ctor_count == 0);
        CHECK(it1->second == CountedVal(5, 5));

        // existing key + single arg (do_insert fast path): same guarantee
        CountedVal::ctor_count = 0;
        auto [it2, ok2] = m.try_emplace(1, 7);
        CHECK_FALSE(ok2);
        CHECK(CountedVal::ctor_count == 0);
        CHECK(it2->second == CountedVal(5, 5));

        // new key + multiple args: exactly one mapped-value ctor
        CountedVal::ctor_count = 0;
        auto [it3, ok3] = m.try_emplace(2, 3, 3);
        CHECK(ok3);
        CHECK(CountedVal::ctor_count == 1);
        CHECK(it3->second == CountedVal(3, 3));

        // new key + zero args: exactly one default ctor
        CountedVal::ctor_count = 0;
        auto [it4, ok4] = m.try_emplace(3);
        CHECK(ok4);
        CHECK(CountedVal::ctor_count == 1);
        CHECK(it4->second == CountedVal());
        CHECK(m.size() == 3);
    };

    M5 m5;
    test_map(m5);
    M6 m6;
    test_map(m6);
    M7 m7;
    test_map(m7);
    M8 m8;
    test_map(m8);
}

// ============================================================================
// 8d. try_emplace multi-arg across rehash / erase / reinsert cycles
// ============================================================================
TEST_CASE_TEMPLATE("try_emplace multi-arg across rehash and erase cycles", Map, emhash5::HashMap<int, MultiArg>,
                   emhash6::HashMap<int, MultiArg>, emhash7::HashMap<int, MultiArg>, emhash8::HashMap<int, MultiArg>) {
    Map m;

    for (int i = 0; i < 1000; ++i) {
        auto [it, ok] = m.try_emplace(i, i % 9, i % 7);
        CHECK(ok);
        CHECK(it != m.end());
    }
    CHECK(m.size() == 1000);
    for (int i = 0; i < 1000; ++i)
        CHECK(m.at(i) == MultiArg(i % 9, i % 7));

    // erase half, reinsert with different ctor args
    for (int i = 0; i < 1000; i += 2)
        m.erase(i);
    CHECK(m.size() == 500);
    for (int i = 0; i < 1000; i += 2) {
        auto [it, ok] = m.try_emplace(i, i % 8, i % 5);
        CHECK(ok);
        CHECK(it->second == MultiArg(i % 8, i % 5));
    }

    // remaining odd keys keep original values, multi-arg try_emplace must not overwrite
    for (int i = 1; i < 1000; i += 2)
        CHECK_FALSE(m.try_emplace(i, 0, 0).second);
    for (int i = 1; i < 1000; i += 2)
        CHECK(m.at(i) == MultiArg(i % 9, i % 7));
    CHECK(m.size() == 1000);
}

// ============================================================================
// 8e. try_emplace multi-arg with std::string keys and values (std::string(n, ch))
// ============================================================================
TEST_CASE_TEMPLATE("try_emplace multi-arg with string key/value", Map, emhash5::HashMap<std::string, std::string>,
                   emhash6::HashMap<std::string, std::string>, emhash7::HashMap<std::string, std::string>,
                   emhash8::HashMap<std::string, std::string>) {
    Map m;

    // std::string(count, ch) is a natural multi-arg mapped-value ctor
    auto [it1, ok1] = m.try_emplace("alpha", 3u, 'a');
    CHECK(ok1);
    CHECK(it1->first == "alpha");
    CHECK(it1->second == "aaa");

    // rvalue key overload with multiple value args (key moved in)
    std::string key = "beta";
    auto [it2, ok2] = m.try_emplace(std::move(key), 2u, 'b');
    CHECK(ok2);
    CHECK(it2->first == "beta");
    CHECK(it2->second == "bb");

    // zero value args -> empty string
    auto [it3, ok3] = m.try_emplace("gamma");
    CHECK(ok3);
    CHECK(it3->second.empty());

    // growth across rehash with SSO-escaping values, rvalue keys
    for (int i = 0; i < 200; ++i) {
        auto [it, ok] = m.try_emplace("k" + std::to_string(i), 40u, 'x');
        CHECK(ok);
        CHECK(it->second == std::string(40, 'x'));
    }
    CHECK(m.size() == 203);
    CHECK(m.at("k0") == std::string(40, 'x'));
    CHECK(m.at("k199") == std::string(40, 'x'));
    CHECK(m.at("alpha") == "aaa");
    CHECK(m.at("beta") == "bb");
    CHECK(m.at("gamma").empty());

    // existing keys untouched
    CHECK_FALSE(m.try_emplace("alpha", 9u, 'z').second);
    CHECK(m.at("alpha") == "aaa");
}

// ============================================================================
// 8f. try_emplace forwards move-only multi-arg constructor arguments
// ============================================================================
struct MoveVal {
    std::unique_ptr<int> p;
    int y = 0;
    MoveVal() = default;
    explicit MoveVal(std::unique_ptr<int> x) : p(std::move(x)) {}
    MoveVal(std::unique_ptr<int> x, int yy) : p(std::move(x)), y(yy) {}
};

TEST_CASE_TEMPLATE("try_emplace forwards move-only multi-arg ctors", Map, emhash5::HashMap<int, MoveVal>,
                   emhash6::HashMap<int, MoveVal>, emhash7::HashMap<int, MoveVal>, emhash8::HashMap<int, MoveVal>) {
    Map m;

    // two-arg move-only ctor
    auto [it1, ok1] = m.try_emplace(1, std::make_unique<int>(7), 8);
    CHECK(ok1);
    CHECK(*it1->second.p == 7);
    CHECK(it1->second.y == 8);

    // single-arg move-only ctor
    auto [it2, ok2] = m.try_emplace(2, std::make_unique<int>(42));
    CHECK(ok2);
    CHECK(*it2->second.p == 42);

    // zero args -> default-constructed (null pointer)
    auto [it3, ok3] = m.try_emplace(3);
    CHECK(ok3);
    CHECK_FALSE(static_cast<bool>(it3->second.p));

    // existing key: move-only argument must NOT be consumed
    auto raw = std::make_unique<int>(99);
    auto [it4, ok4] = m.try_emplace(1, std::move(raw), 1);
    CHECK_FALSE(ok4);
    CHECK(raw != nullptr);
    CHECK(*raw == 99);
    CHECK(*m.at(1).p == 7);

    // container move still works with move-only mapped type
    Map m2 = std::move(m);
    CHECK(*m2.at(2).p == 42);
    CHECK_FALSE(static_cast<bool>(m2.at(3).p));
}

// ============================================================================
// 8g. try_emplace hint overload with multi-arg (emhash5)
// ============================================================================
TEST_CASE("try_emplace hint overload with multi-arg (emhash5)") {
    emhash5::HashMap<int, MultiArg> m;

    auto it1 = m.try_emplace(m.end(), 1, 4, 2);
    CHECK(it1->second == MultiArg(4, 2));

    auto it2 = m.try_emplace(m.begin(), 2);
    CHECK(it2->second == MultiArg());

    // existing key via hint: no overwrite
    auto it3 = m.try_emplace(m.begin(), 1, 9, 9);
    CHECK(it3->second == MultiArg(4, 2));

    CHECK(m.size() == 2);
    CHECK(m.at(2) == MultiArg());
}

// ============================================================================
// 9. INT_MAX / SIZE_MAX key boundaries
// ============================================================================
TEST_CASE_TEMPLATE("INT_MAX and SIZE_MAX key boundaries", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    K maxKey = std::numeric_limits<K>::max();    // NOLINT(readability-identifier-naming)
    K minKey = std::numeric_limits<K>::is_signed // NOLINT(readability-identifier-naming)
                   ? std::numeric_limits<K>::min()
                   : K{0};

    m[maxKey] = make_kv<V>(1);
    m[minKey] = make_kv<V>(2);
    CHECK(m.size() == 2);
    CHECK(m.at(maxKey) == make_kv<V>(1));
    CHECK(m.at(minKey) == make_kv<V>(2));

    m.erase(maxKey);
    CHECK_FALSE(m.contains(maxKey));
    CHECK(m.size() == 1);
}

// ============================================================================
// 10. Non-member swap (ADL)
// ============================================================================
TEST_CASE_TEMPLATE("non-member swap (ADL)", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map a;
    Map b;
    a[make_kv<K>(1)] = make_kv<V>(10);
    a[make_kv<K>(2)] = make_kv<V>(20);
    b[make_kv<K>(3)] = make_kv<V>(30);

    swap(a, b);

    CHECK(a.size() == 1);
    CHECK(b.size() == 2);
    CHECK(a.at(make_kv<K>(3)) == make_kv<V>(30));
    CHECK(b.at(make_kv<K>(1)) == make_kv<V>(10));
}

// ============================================================================
// 11. Rehash during iteration does not crash (sequential, safe)
// ============================================================================
TEST_CASE_TEMPLATE("rehash then iterate consistency", Map, AllIntMaps) {
    using K = typename Map::key_type;
    Map m;
    for (int i = 0; i < 100; ++i)
        m[make_kv<K>(i)] = i;

    // Force rehash by inserting many more
    for (int i = 100; i < 1000; ++i)
        m[make_kv<K>(i)] = i;

    // Iterate after rehash — count must match
    size_t count = 0;
    for (auto it = m.begin(); it != m.end(); ++it)
        ++count;
    CHECK(count == 1000);
}

// ============================================================================
// 12. Self-merge edge case (must not corrupt)
// ============================================================================
TEST_CASE_TEMPLATE("self merge safety", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    for (int i = 0; i < 10; ++i)
        m[make_kv<K>(i)] = make_kv<V>(i);

    // Self-merge: all keys exist, so nothing should change
    m.merge(m);
    CHECK(m.size() == 10);
    for (int i = 0; i < 10; ++i)
        CHECK(m.contains(make_kv<K>(i)));
}

// ============================================================================
// 13. load_factor / max_load_factor / bucket_count
//     emilib's max_load_factor(float) is a no-op (compile-time fixed),
//     so setter verification is emhash-only.
// ============================================================================
TEST_CASE_TEMPLATE("load_factor and bucket_count", Map, AllIntMaps) {
    using K = typename Map::key_type;
    Map m;
    CHECK(m.empty());
    // Note: emilib4 uses lazy allocation, bucket_count() may be 0 for empty map
    // This is valid behavior - bucket_count() > 0 only after first insert

    for (int i = 0; i < 100; ++i)
        m[make_kv<K>(i)] = i;
    CHECK(m.size() == 100);
    CHECK(m.bucket_count() > 0); // must have buckets after insert
    CHECK(m.load_factor() > 0.0F);
    CHECK(m.load_factor() <= m.max_load_factor() + 0.01F);
}

TEST_CASE_TEMPLATE("max_load_factor setter (emhash only)", Map, EmhashIntMaps) {
    using K = typename Map::key_type;
    Map m;
    m.max_load_factor(0.99F);
    CHECK(m.max_load_factor() == doctest::Approx(0.99F).epsilon(0.01));
    for (int i = 0; i < 100; ++i)
        m[make_kv<K>(i)] = i;
    CHECK(m.load_factor() <= m.max_load_factor() + 0.01F);
}

TEST_CASE_TEMPLATE("reserve and rehash", Map, AllIntMaps) {
    using K = typename Map::key_type;
    Map m;
    m.reserve(5000);
    auto bc_after_reserve = m.bucket_count();
    CHECK(bc_after_reserve >= 5000);

    for (int i = 0; i < 1000; ++i)
        m[make_kv<K>(i)] = i;
    CHECK(m.size() == 1000);
    // reserve should have prevented multiple rehashes
    CHECK(m.bucket_count() == bc_after_reserve);
}

TEST_CASE_TEMPLATE("rehash zero on empty map", Map, AllIntMaps) {
    Map m;
    CHECK(m.empty());
    m.rehash(0); // must not crash; allocates minimum buckets
    CHECK(m.empty());
    // Map remains usable after rehash(0)
    using K = typename Map::key_type;
    m[make_kv<K>(1)] = 10;
    CHECK(m.size() == 1);
    CHECK(m.at(make_kv<K>(1)) == 10);
}

TEST_CASE_TEMPLATE("rehash zero on non-empty map is no-op", Map, AllIntMaps) {
    using K = typename Map::key_type;
    Map m;
    for (int i = 0; i < 100; ++i)
        m[make_kv<K>(i)] = i;
    auto bc_before = m.bucket_count();
    auto size_before = m.size();

    m.rehash(0); // 0 < _num_filled, so returns immediately
    CHECK(m.size() == size_before);
    CHECK(m.bucket_count() == bc_before);
    for (int i = 0; i < 100; ++i)
        CHECK(m.at(make_kv<K>(i)) == i);
}

// ============================================================================
// 14. insert_unique at high load factor (trigger rehash path)
// ============================================================================
TEST_CASE_TEMPLATE("insert_unique high load", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    m.max_load_factor(0.9F);
    m.reserve(100);

    // Fill to near capacity using insert_unique (keys guaranteed unique)
    for (int i = 0; i < 90; ++i) {
        m.insert_unique(make_kv<K>(i), make_kv<V>(i * 2));
    }
    CHECK(m.size() == 90);
    for (int i = 0; i < 90; ++i)
        CHECK(m.at(make_kv<K>(i)) == make_kv<V>(i * 2));
}

// ============================================================================
// 15. erase iterator returns correct next (main bucket promotion)
//     This tests the fix for emhash6/7 lazy _bmask init bug.
//     Only emhash5-8: emilib1/3 erase(iterator) returns void.
// ============================================================================
TEST_CASE_TEMPLATE("erase iterator sequential completeness", Map, EmhashIntMaps) {
    using K = typename Map::key_type;
    Map m;
    const int N = 200;
    for (int i = 0; i < N; ++i)
        m[make_kv<K>(i)] = i;

    // Erase all even keys via iterator-based erase_if pattern
    size_t erased = 0;
    for (auto it = m.begin(); it != m.end();) {
        if (it->second % 2 == 0) {
            it = m.erase(it);
            ++erased;
        } else {
            ++it;
        }
    }
    CHECK(erased == N / 2);
    CHECK(m.size() == N / 2);
    // All odd keys must survive
    for (int i = 1; i < N; i += 2)
        CHECK(m.contains(make_kv<K>(i)));
    // All even keys must be gone
    for (int i = 0; i < N; i += 2)
        CHECK_FALSE(m.contains(make_kv<K>(i)));
}

TEST_CASE_TEMPLATE("erase every other element by key", Map, AllIntMaps) {
    using K = typename Map::key_type;
    Map m;
    const int N = 300;
    for (int i = 0; i < N; ++i)
        m[make_kv<K>(i)] = i;

    // Erase keys 0, 2, 4, ... by key (not iterator)
    for (int i = 0; i < N; i += 2)
        m.erase(make_kv<K>(i));
    CHECK(m.size() == N / 2);
    for (int i = 1; i < N; i += 2)
        CHECK(m.contains(make_kv<K>(i)));

    // Re-insert erased keys
    for (int i = 0; i < N; i += 2)
        m[make_kv<K>(i)] = i;
    CHECK(m.size() == N);
    for (int i = 0; i < N; ++i)
        CHECK(m.contains(make_kv<K>(i)));
}

// ============================================================================
// 16. clear and reuse after heavy erase
// ============================================================================
TEST_CASE_TEMPLATE("clear and reuse after erase", Map, AllIntMaps) {
    using K = typename Map::key_type;
    using V = typename Map::mapped_type;
    Map m;
    for (int i = 0; i < 500; ++i)
        m[make_kv<K>(i)] = make_kv<V>(i);

    // Erase half
    for (int i = 0; i < 250; ++i)
        m.erase(make_kv<K>(i));
    CHECK(m.size() == 250);

    // Clear and refill with different keys
    m.clear();
    CHECK(m.empty());
    for (int i = 1000; i < 1500; ++i)
        m[make_kv<K>(i)] = make_kv<V>(i);
    CHECK(m.size() == 500);
    for (int i = 1000; i < 1500; ++i)
        CHECK(m.at(make_kv<K>(i)) == make_kv<V>(i));
}

// ============================================================================
// 17. erase_if coverage (was previously skipped due to emhash6/7 erase bug,
//     now fixed. emilib uses erase(it++) which is safe — _erase doesn't move
//     data between buckets.)
// ============================================================================
TEST_CASE_TEMPLATE("erase_if removes even values", Map, AllIntMaps) {
    using K = typename Map::key_type;
    Map m;
    const int N = 200;
    for (int i = 0; i < N; ++i)
        m[make_kv<K>(i)] = i;

    auto erased = m.erase_if([](const auto& kv) { return kv.second % 2 == 0; });
    CHECK(erased == N / 2);
    CHECK(m.size() == N / 2);
    for (int i = 1; i < N; i += 2)
        CHECK(m.contains(make_kv<K>(i)));
    for (int i = 0; i < N; i += 2)
        CHECK_FALSE(m.contains(make_kv<K>(i)));
}

TEST_CASE_TEMPLATE("erase_if removes none", Map, AllIntMaps) {
    using K = typename Map::key_type;
    Map m;
    for (int i = 0; i < 50; ++i)
        m[make_kv<K>(i)] = i;
    auto erased = m.erase_if([](const auto&) { return false; });
    CHECK(erased == 0);
    CHECK(m.size() == 50);
}

TEST_CASE_TEMPLATE("erase_if removes all", Map, AllIntMaps) {
    using K = typename Map::key_type;
    Map m;
    for (int i = 0; i < 50; ++i)
        m[make_kv<K>(i)] = i;
    auto erased = m.erase_if([](const auto&) { return true; });
    CHECK(erased == 50);
    CHECK(m.empty());
}

TEST_CASE_TEMPLATE("erase_if large scale stress", Map, AllIntMaps) {
    using K = typename Map::key_type;
    Map m;
    const int N = 1000;
    for (int i = 0; i < N; ++i)
        m[make_kv<K>(i)] = i;

    // Erase multiples of 3
    auto erased = m.erase_if([](const auto& kv) { return kv.second % 3 == 0; });
    CHECK(erased == (N + 2) / 3);
    CHECK(m.size() == N - (N + 2) / 3);
    for (int i = 0; i < N; ++i) {
        if (i % 3 == 0)
            CHECK_FALSE(m.contains(make_kv<K>(i)));
        else
            CHECK(m.contains(make_kv<K>(i)));
    }

    // Erase remaining multiples of 5
    erased = m.erase_if([](const auto& kv) { return kv.second % 5 == 0; });
    CHECK(m.size() == N - (N + 2) / 3 - erased);
    // Re-insert some
    for (int i = 0; i < N; i += 3)
        m[make_kv<K>(i)] = i;
    CHECK(m.size() == N - erased);
}

TEST_CASE_TEMPLATE("erase_if return value and idempotency", Map, AllIntMaps) {
    using K = typename Map::key_type;
    Map m;
    for (int i = 0; i < 100; ++i)
        m[make_kv<K>(i)] = i;

    auto e1 = m.erase_if([](const auto& kv) { return kv.second < 50; });
    CHECK(e1 == 50);
    auto e2 = m.erase_if([](const auto& kv) { return kv.second < 50; });
    CHECK(e2 == 0);
    CHECK(m.size() == 50);
}

// ============================================================================
// 18. operator= with low load factor (emhash5/6/7/8 only)
//     When rhs.load_factor() < EMH_MIN_LOAD_FACTOR (0.25), operator= takes
//     a special path: clear + dealloc + rehash + insert_unique, instead of
//     bulk-copying buckets. This test forces that path.
// ============================================================================
TEST_CASE_TEMPLATE("copy assign low load factor", Map, EmhashIntMaps) {
    using K = typename Map::key_type;
    Map src;
    // reserve far more buckets than needed so load_factor << 0.25
    src.reserve(2000);
    for (int i = 0; i < 10; ++i)
        src[make_kv<K>(i)] = i;
    CHECK(src.load_factor() < 0.25F);

    Map dst;
    for (int i = 500; i < 510; ++i)
        dst[make_kv<K>(i)] = i; // pre-fill dst
    CHECK(dst.size() == 10);

    dst = src; // triggers low-load-factor branch in emhash5/6/7/8

    CHECK(dst.size() == 10);
    for (int i = 0; i < 10; ++i) {
        CHECK(dst.at(make_kv<K>(i)) == i);
        CHECK_FALSE(dst.contains(make_kv<K>(500 + i)));
    }
}

TEST_CASE_TEMPLATE("copy assign low load factor to empty", Map, EmhashIntMaps) {
    using K = typename Map::key_type;
    Map src;
    src.reserve(2000);
    for (int i = 0; i < 5; ++i)
        src[make_kv<K>(i)] = i;
    CHECK(src.load_factor() < 0.25F);

    Map dst;
    dst = src; // low-load branch with empty dst

    CHECK(dst.size() == 5);
    for (int i = 0; i < 5; ++i)
        CHECK(dst.at(make_kv<K>(i)) == i);
}

TEST_CASE_TEMPLATE("copy construct low load factor with elements", Map, EmhashIntMaps) {
    // Coverage: copy constructor low load factor branch with non-empty map.
    // When rhs.load_factor() <= EMH_MIN_LOAD_FACTOR (0.25), copy ctor calls
    // init() then inserts elements via insert_unique loop.
    // Need: load_factor <= 0.25 AND elements > 0 to trigger loop body.
    using K = typename Map::key_type;
    Map src;
    src.reserve(200); // large bucket count
    for (int i = 0; i < 3; ++i)
        src[make_kv<K>(i)] = i * 100;
    CHECK(src.load_factor() < 0.25F); // 3/200 = 0.015 <= 0.25
    CHECK(src.size() == 3);

    Map dst(src); // copy constructor - triggers low-load branch with 3 elements

    CHECK(dst.size() == 3);
    for (int i = 0; i < 3; ++i)
        CHECK(dst.at(make_kv<K>(i)) == i * 100);
    // emhash9 clones its index verbatim, so the copy keeps the same bucket
    // count and load factor; the other maps compact the copy into fewer
    // buckets. Accept either, but never a sparser copy.
    CHECK(dst.load_factor() >= src.load_factor());
}

TEST_CASE_TEMPLATE("copy assign after mass erase", Map, EmhashIntMaps) {
    using K = typename Map::key_type;
    // Another way to get low load factor: insert many, erase most.
    // erase() doesn't shrink buckets, so load_factor drops.
    Map src;
    for (int i = 0; i < 200; ++i)
        src[make_kv<K>(i)] = i;
    for (int i = 0; i < 190; ++i)
        src.erase(make_kv<K>(i));
    CHECK(src.size() == 10);
    CHECK(src.load_factor() < 0.25F);

    Map dst;
    dst = src;

    CHECK(dst.size() == 10);
    for (int i = 190; i < 200; ++i)
        CHECK(dst.at(make_kv<K>(i)) == i);
}

// ============================================================================
// 19. erase_bucket main bucket promotion with trivially copyable types
//     When is_trivially_copyable<KeyT,ValueT>() is true, erase_bucket uses
//     operator= instead of swap to move data from next_bucket to main_bucket.
//     This test forces hash collisions so deletion triggers that path.
// ============================================================================
struct CollisionHash {
    size_t operator()(int k) const noexcept { return static_cast<size_t>(k) / 4; }
};

TEST_CASE_TEMPLATE("erase_key main bucket promotion trivially copyable", Map, map5<int, int, CollisionHash>,
                   map6<int, int, CollisionHash>, map7<int, int, CollisionHash>) {
    // keys 0,1,2,3 all hash to bucket 0; key 0 occupies main bucket.
    // erase(key) calls erase_key() which has its own is_trivially_copyable()
    // branch (operator= for trivially copyable, swap otherwise).
    Map m;
    for (int i = 0; i < 4; ++i)
        m[i] = i * 100;
    CHECK(m.size() == 4);

    // Erase main bucket key (key 0) — triggers is_trivially_copyable() == true
    // path: EMH_PKV(_pairs, bucket) = EMH_PKV(_pairs, next_bucket)
    m.erase(0);
    CHECK(m.size() == 3);
    CHECK_FALSE(m.contains(0));
    CHECK(m.at(1) == 100);
    CHECK(m.at(2) == 200);
    CHECK(m.at(3) == 300);

    // Erase another main-bucket key in a different collision chain
    // keys 4,5,6,7 all hash to bucket 1
    for (int i = 4; i < 8; ++i)
        m[i] = i * 100;
    m.erase(4);
    CHECK_FALSE(m.contains(4));
    CHECK(m.at(5) == 500);

    // Erase all remaining to stress the promotion path repeatedly
    for (int i = 1; i < 8; ++i) {
        if (i != 4)
            m.erase(i);
    }
    CHECK(m.empty());
}

TEST_CASE_TEMPLATE("erase_bucket via iterator main bucket promotion trivially copyable", Map,
                   map5<int, int, CollisionHash>, map6<int, int, CollisionHash>, map7<int, int, CollisionHash>) {
    // erase(iterator) calls erase_bucket() which has a SEPARATE
    // is_trivially_copyable() branch from erase_key().
    // This test forces hash collisions and erases via iterator to cover
    // the operator= path in erase_bucket (hash_table7 line 1416).
    Map m;
    for (int i = 0; i < 4; ++i)
        m[i] = i * 100;
    CHECK(m.size() == 4);

    // Find key 0 (main bucket) and erase via iterator
    auto it = m.find(0);
    CHECK(it != m.end());
    m.erase(it);
    CHECK(m.size() == 3);
    CHECK_FALSE(m.contains(0));
    CHECK(m.at(1) == 100);
    CHECK(m.at(2) == 200);
    CHECK(m.at(3) == 300);

    // Add more collisions (keys 4,5,6,7 hash to bucket 1) and erase via iterator
    for (int i = 4; i < 8; ++i)
        m[i] = i * 100;
    it = m.find(4);
    CHECK(it != m.end());
    m.erase(it);
    CHECK_FALSE(m.contains(4));
    CHECK(m.at(5) == 500);

    // Erase remaining main-bucket keys via iterator
    for (int i = 1; i < 8; ++i) {
        if (i == 4)
            continue;
        auto it2 = m.find(i);
        if (it2 != m.end())
            m.erase(it2);
    }
    CHECK(m.empty());
}

// ============================================================================
// 20. iterator::init() on end() position (bucket >= bucket_count)
//     Covers the _bmask = 0 branch in emilib/emhash iterator init()
// ============================================================================
TEST_CASE_TEMPLATE("iterator init on end covers _bmask=0 branch", Map, imap2<int, int>, imap3<int, int>, map6<int, int>,
                   map7<int, int>) {
    Map m;
    for (int i = 0; i < 10; ++i)
        m[i] = i * 10;
    CHECK(m.size() == 10);

    // end() iterator has _bucket = bucket_count, so init() should set _bmask = 0
    auto it = m.end();
    it.init(); // explicitly call init() to trigger _bmask = 0 branch for coverage

    // Iterator still points to end position after init()
    CHECK(it == m.end());
}

// ============================================================================
// 21. emhash9-specific: sparse clear and saturated-counter fallback
//     Migrated from the retired unit/test_emhash9.cpp.
// ============================================================================
namespace {
struct constant_hash {
    size_t operator()(int) const noexcept { return 0x5bd1e995u; }
};
} // namespace

TEST_CASE("emhash9 sparse clear is immediately reusable") {
    constexpr int N = 20000;
    emhash9::HashMap<int, int> m;
    m.reserve(N);
    for (int i = 0; i < N; ++i)
        m[i] = i * 3;

    // Keep only a few values in a large index: n * 8 < groups, so clear()
    // takes the sparse path.  It must be immediately reusable afterwards.
    for (int i = 8; i < N; ++i)
        CHECK(m.erase(i) == 1);
    m.clear();
    CHECK(m.empty());
    CHECK(m.begin() == m.end());
    for (int i = 0; i < N; ++i)
        m[i] = i * 5;
    CHECK(m.size() == static_cast<size_t>(N));
    for (int i = 0; i < N; ++i)
        CHECK(m.at(i) == i * 5);
}

TEST_CASE("emhash9 saturated-counter fallback on sparse clear") {
    constexpr int M = 5000;
    emhash9::HashMap<int, int, constant_hash> bad;
    bad.reserve(M);
    for (int i = 0; i < M; ++i)
        bad[i] = i;
    // The last value is far from home, and the home counters are saturated.
    // Sparse clear must detect that and fall back to a complete index reset.
    for (int i = 0; i < M - 1; ++i)
        CHECK(bad.erase(i) == 1);
    bad.clear();
    CHECK(bad.empty());
    for (int i = 0; i < 1000; ++i)
        bad[i] = i + 1;
    CHECK(bad.size() == 1000);
    for (int i = 0; i < 1000; ++i)
        CHECK(bad.at(i) == i + 1);
    bad.clear();
    CHECK(bad.empty());
}
