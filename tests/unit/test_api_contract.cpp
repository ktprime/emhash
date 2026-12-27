// unit/test_api_contract.cpp
// Compile-time API contract enforcement.
// Every map/set implementation must expose the documented surface; presence is
// checked with detection idioms so an API regression (method removed/renamed
// or a signature narrowing, issue #104 style) fails at build time instead of
// at user compile time.
//
// Documented deviations are asserted explicitly, so changing one requires a
// conscious decision (flip the assertion together with the documentation):
//   - only hash_table5 provides try_emplace(hint, ...)
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "common/maps.hpp"
#include "emhash/version.hpp"

#include <array>
#include <cstddef>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

// ============================================================================
// Detection idiom: EMH_COMPILES(name, expr) defines name<M>::value which is
// true when `expr` is a valid expression for an M& instance.
// ============================================================================
#define EMH_COMPILES(name, expr)                                                                                       \
    template <typename M, typename = void> struct name : std::false_type {};                                           \
    template <typename M> struct name<M, std::void_t<decltype(expr)>> : std::true_type {}

EMH_COMPILES(has_at, std::declval<M&>().at(0));
EMH_COMPILES(has_subscript, std::declval<M&>()[0]);
EMH_COMPILES(has_find, std::declval<M&>().find(0));
EMH_COMPILES(has_count, std::declval<M&>().count(0));
EMH_COMPILES(has_contains, std::declval<M&>().contains(0));
EMH_COMPILES(has_erase_key, std::declval<M&>().erase(0));
EMH_COMPILES(has_clear, std::declval<M&>().clear());
EMH_COMPILES(has_reserve, std::declval<M&>().reserve(16));
EMH_COMPILES(has_rehash, std::declval<M&>().rehash(16));
EMH_COMPILES(has_load_factor, std::declval<M&>().load_factor());
EMH_COMPILES(has_max_load_factor, std::declval<M&>().max_load_factor(0.8f));
EMH_COMPILES(has_iterators, std::declval<M&>().begin() != std::declval<M&>().end());
EMH_COMPILES(has_insert_value, std::declval<M&>().insert(typename M::value_type(0, 1)));
EMH_COMPILES(has_insert_convertible, std::declval<M&>().insert(std::declval<std::pair<short, double>>()));
EMH_COMPILES(has_insert_hint,
             std::declval<M&>().insert(std::declval<typename M::const_iterator>(), typename M::value_type(0, 1)));
EMH_COMPILES(has_insert_hint_convertible, std::declval<M&>().insert(std::declval<typename M::const_iterator>(),
                                                                    std::declval<std::pair<short, double>>()));
EMH_COMPILES(has_erase_range, std::declval<M&>().erase(std::declval<typename M::const_iterator>(),
                                                       std::declval<typename M::const_iterator>()));
EMH_COMPILES(has_emplace_kv, std::declval<M&>().emplace(0, 1));
EMH_COMPILES(has_emplace_value, std::declval<M&>().emplace(typename M::value_type(0, 1)));
EMH_COMPILES(has_emplace_piecewise,
             std::declval<M&>().emplace(std::piecewise_construct, std::make_tuple(0), std::make_tuple(1)));
EMH_COMPILES(has_insert_or_assign, std::declval<M&>().insert_or_assign(0, 1));
EMH_COMPILES(has_try_emplace_0, std::declval<M&>().try_emplace(0));
EMH_COMPILES(has_try_emplace_1, std::declval<M&>().try_emplace(0, 1));
EMH_COMPILES(has_try_emplace_n, std::declval<M&>().try_emplace(0, 1, 2));
EMH_COMPILES(has_hint_try_emplace, std::declval<M&>().try_emplace(std::declval<M&>().begin(), 0));
EMH_COMPILES(has_try_get, std::declval<M&>().try_get(1, std::declval<typename M::mapped_type&>()));
EMH_COMPILES(has_set_get, std::declval<M&>().set_get(std::declval<const typename M::key_type&>(),
                                                     std::declval<const typename M::mapped_type&>()));
// 3-argument set_get(key, val, old_out) -> bool (emilib1-3 shape; emhash5/8 have it too)
EMH_COMPILES(has_set_get3, std::declval<M&>().set_get(std::declval<const typename M::key_type&>(),
                                                      std::declval<const typename M::mapped_type&>(),
                                                      std::declval<typename M::mapped_type&>()));
EMH_COMPILES(has_try_set, std::declval<M&>().try_set(std::declval<const typename M::key_type&>(),
                                                     std::declval<const typename M::mapped_type&>()));
EMH_COMPILES(has_emplace_hint, std::declval<M&>().emplace_hint(std::declval<M&>().begin(), 0, 1));
EMH_COMPILES(has_merge, std::declval<M&>().merge(std::declval<M&>()));
EMH_COMPILES(has_hetero_find, std::declval<M&>().find(std::declval<const std::string_view&>()));
EMH_COMPILES(has_hetero_at, std::declval<M&>().at(std::declval<const std::string_view&>()));
EMH_COMPILES(has_hetero_equal_range, std::declval<M&>().equal_range(std::declval<const std::string_view&>()));
EMH_COMPILES(has_hetero_erase, std::declval<M&>().erase(std::declval<const std::string_view&>()));
EMH_COMPILES(has_hetero_ptr_try_get, std::declval<M&>().try_get(std::declval<const std::string_view&>()));
EMH_COMPILES(has_hetero_ref_try_get, std::declval<M&>().try_get(std::declval<const std::string_view&>(),
                                                                std::declval<typename M::mapped_type&>()));
EMH_COMPILES(has_ptr_try_get, std::declval<M&>().try_get(0));
EMH_COMPILES(has_hash, std::declval<const M&>().hash(0));
EMH_COMPILES(has_find_with_hash, std::declval<M&>().find_with_hash(0, uint64_t{0}));
EMH_COMPILES(has_const_find_with_hash, std::declval<const M&>().find_with_hash(0, uint64_t{0}));
EMH_COMPILES(has_insert_key, std::declval<M&>().insert(0));
EMH_COMPILES(has_insert_unique, std::declval<M&>().insert_unique(0, 1));
EMH_COMPILES(has_hash_function, std::declval<const M&>().hash_function());
EMH_COMPILES(has_key_eq, std::declval<const M&>().key_eq());
EMH_COMPILES(has_gord, std::declval<const M&>().get_or_return_default(0));
// specifically the pointer-returning try_get(key, uint64_t hash) overload
EMH_COMPILES(has_try_get_hash,
             std::declval<M&>().try_get(std::declval<const typename M::key_type&>(), std::declval<uint64_t>()));
// raw-bucket _erase(size_t) — must be private (not callable from outside)
EMH_COMPILES(has_raw_bucket_erase, std::declval<M&>()._erase(std::declval<size_t>()));
// two-int insert: must NOT match the range-insert template (int is not an iterator)
EMH_COMPILES(has_insert_two_ints, std::declval<M&>().insert(3, 4));
// (first, last) range constructor
EMH_COMPILES(has_range_ctor, M(std::declval<const int*>(), std::declval<const int*>()));
// load-factor constructors and emilib extension parity (emilib1-3)
EMH_COMPILES(has_ctor_load_factor, M(std::declval<typename M::size_type>(), 0.8f));
EMH_COMPILES(has_ctor_load_factor_alloc,
             M(std::declval<typename M::size_type>(), 0.8f, std::declval<typename M::allocator_type>()));
EMH_COMPILES(has_min_load_factor, std::declval<const M&>().min_load_factor());
EMH_COMPILES(has_insert_unique2, std::declval<M&>().insert_unique2(0, 1));
EMH_COMPILES(has_dump_statics, std::declval<const M&>().dump_statics());

// erase(it) return shape: emhash5-8 return the next iterator; emilib1-4 return void
template <typename M, typename = void> struct erase_it_returns_iterator : std::false_type {};
template <typename M>
struct erase_it_returns_iterator<M, std::void_t<decltype(std::declval<M&>().erase(std::declval<M&>().begin()))>>
    : std::is_same<decltype(std::declval<M&>().erase(std::declval<M&>().begin())), typename M::iterator> {};

// iterator category: only emhash8 map/set expose bidirectional iterators
template <typename M> using iter_category_t = typename std::iterator_traits<typename M::iterator>::iterator_category;
template <typename M, typename = void> struct bidirectional_iterator : std::false_type {};
template <typename M>
struct bidirectional_iterator<M, std::void_t<iter_category_t<M>>>
    : std::is_same<iter_category_t<M>, std::bidirectional_iterator_tag> {};

// Generic predicate for member erase_if detection (no lambdas in unevaluated
// operands before C++20).
struct FalsePred {
    template <typename T> bool operator()(const T&) const { return false; }
};

// Transparent string hasher used by the heterogeneous matrix below. It
// accepts both std::string and std::string_view, so a failed invocation also
// catches implementations that still force a KeyT conversion in their hash.
struct TransparentStringHash {
    using is_transparent = void;
    size_t operator()(const std::string& s) const noexcept { return std::hash<std::string>{}(s); }
    size_t operator()(const std::string_view& sv) const noexcept { return std::hash<std::string_view>{}(sv); }
};
EMH_COMPILES(has_erase_if, std::declval<M&>().erase_if(std::declval<FalsePred>()));

// Multi-arg try_emplace needs a value type with a multi-argument constructor
// and a default constructor (for the zero-arg form).
struct Ctor2 {
    int v = 0;
    Ctor2() = default;
    explicit Ctor2(int x) : v(x) {}
    Ctor2(int x, int y) : v(x * 10 + y) {}
};

// ============================================================================
// Contracts
// ============================================================================

// Core STL-facing surface every emhash map (5-8) must provide.
template <typename M> void map_core_contract() {
    static_assert(has_at<M>::value, "map must provide at()");
    static_assert(has_subscript<M>::value, "map must provide operator[]");
    static_assert(has_find<M>::value, "map must provide find()");
    static_assert(has_count<M>::value, "map must provide count()");
    static_assert(has_contains<M>::value, "map must provide contains()");
    static_assert(has_erase_key<M>::value, "map must provide erase(key)");
    static_assert(has_clear<M>::value, "map must provide clear()");
    static_assert(has_reserve<M>::value, "map must provide reserve()");
    static_assert(has_rehash<M>::value, "map must provide rehash()");
    static_assert(has_load_factor<M>::value, "map must provide load_factor()");
    static_assert(has_max_load_factor<M>::value, "map must provide max_load_factor()");
    static_assert(has_iterators<M>::value, "map must provide begin()/end()");
    static_assert(has_insert_value<M>::value, "map must provide insert(value_type)");
    static_assert(has_emplace_kv<M>::value, "map must provide emplace(k, v)");
    static_assert(has_insert_or_assign<M>::value, "map must provide insert_or_assign()");
}

// try_emplace surface (issue #104): zero / one / multiple mapped-value args.
template <typename M> void try_emplace_contract() {
    static_assert(has_try_emplace_0<M>::value, "try_emplace(key) must compile (issue #104)");
    static_assert(has_try_emplace_1<M>::value, "try_emplace(key, v) must compile");
    static_assert(has_try_emplace_n<M>::value, "try_emplace(key, a, b) must compile (issue #104)");
}

// Extended API surface (see README Feature Matrix): all of these must exist
// on every map implementation unless explicitly pinned as a deviation below.
// Note: set_get/try_set availability differs (absent on emhash6/7); try_get is
// uniform since the former EMH_EXT gate was removed. Shapes are pinned in the
// deviations test case below.
template <typename M> void extended_map_contract() {
    static_assert(has_erase_if<M>::value, "map must provide member erase_if(pred)");
    static_assert(has_merge<M>::value, "map must provide merge(other)");
    static_assert(has_insert_unique<M>::value, "map must provide insert_unique(key)");
    static_assert(has_try_emplace_0<M>::value && has_try_emplace_1<M>::value && has_try_emplace_n<M>::value,
                  "try_emplace surface (issue #104)");
    static_assert(has_insert_or_assign<M>::value, "map must provide insert_or_assign()");
}

// Basic surface every set (emhash2/4/8 + emilib2/3) must provide.
template <typename S> void set_core_contract() {
    static_assert(has_insert_key<S>::value, "set must provide insert(key)");
    static_assert(has_find<S>::value, "set must provide find()");
    static_assert(has_count<S>::value, "set must provide count()");
    static_assert(has_erase_key<S>::value, "set must provide erase(key)");
    static_assert(has_clear<S>::value, "set must provide clear()");
    static_assert(has_iterators<S>::value, "set must provide begin()/end()");
}

// ============================================================================
// Test cases (instantiate the contracts; the checks themselves are compile-time)
// ============================================================================
TEST_CASE("API contract: version macros match C++ constants") {
    static_assert(EMHASH_VERSION_CODE ==
                  ((EMHASH_VERSION_MAJOR << 16) | (EMHASH_VERSION_MINOR << 8) | EMHASH_VERSION_PATCH));
    static_assert(EMHASH_VERSION_AT_LEAST(EMHASH_VERSION_MAJOR, EMHASH_VERSION_MINOR, EMHASH_VERSION_PATCH));
    static_assert(!EMHASH_VERSION_BEFORE(EMHASH_VERSION_MAJOR, EMHASH_VERSION_MINOR, EMHASH_VERSION_PATCH));

    CHECK(emhash::version_major == EMHASH_VERSION_MAJOR);
    CHECK(emhash::version_minor == EMHASH_VERSION_MINOR);
    CHECK(emhash::version_patch == EMHASH_VERSION_PATCH);
    CHECK(emhash::version_code == EMHASH_VERSION_CODE);
    CHECK(std::string(emhash::version_string) == EMHASH_VERSION_STRING);
    CHECK(std::string(emhash::version_string) == std::to_string(EMHASH_VERSION_MAJOR) + "." +
                                                     std::to_string(EMHASH_VERSION_MINOR) + "." +
                                                     std::to_string(EMHASH_VERSION_PATCH));
}

TEST_CASE("API contract: all 8 maps core surface") {
    map_core_contract<map5<int, int>>();
    map_core_contract<map6<int, int>>();
    map_core_contract<map7<int, int>>();
    map_core_contract<map8<int, int>>();
    map_core_contract<imap1<int, int>>();
    map_core_contract<imap2<int, int>>();
    map_core_contract<imap3<int, int>>();
    map_core_contract<imap4<int, int>>();
    CHECK(true);
}

template <typename M> void prehash_lookup_contract() {
    static_assert(has_hash<M>::value, "map must expose hash(key) for precomputed-hash lookup");
    static_assert(has_find_with_hash<M>::value, "map must expose find_with_hash(key, hash)");
    static_assert(has_const_find_with_hash<M>::value, "const map must expose find_with_hash(key, hash)");
}

TEST_CASE("API contract: portable precomputed-hash lookup") {
    prehash_lookup_contract<map5<int, int>>();
    prehash_lookup_contract<map6<int, int>>();
    prehash_lookup_contract<map7<int, int>>();
    prehash_lookup_contract<map8<int, int>>();
    prehash_lookup_contract<map9<int, int>>();
    CHECK(true);
}

namespace {
struct PrehashKey {
    int value;
    bool operator==(const PrehashKey& other) const { return value == other.value; }
};

struct PrehashHasher {
    static inline size_t calls = 0;
    size_t operator()(const PrehashKey& key) const noexcept {
        ++calls;
        return static_cast<size_t>(key.value) * 0x9E3779B1u;
    }
};

template <typename M> void prehash_lookup_runtime() {
    using hash_type = decltype(std::declval<const M&>().hash(PrehashKey{0}));
    M map;
    for (int i = 0; i < 64; ++i)
        static_cast<void>(map.emplace(PrehashKey{i}, i));

    std::array<std::pair<PrehashKey, hash_type>, 128> queries;
    for (std::size_t i = 0; i < 64; ++i) {
        PrehashKey key{static_cast<int>(i)};
        queries[i] = {key, map.hash(key)};
    }
    for (std::size_t i = 64; i < 128; ++i) {
        PrehashKey key{static_cast<int>(i * 7)};
        queries[i] = {key, map.hash(key)};
    }

    PrehashHasher::calls = 0;
    const M& const_map = map;
    for (std::size_t i = 0; i < 128; ++i) {
        const auto& [key, hash] = queries[i];
        auto it = map.find_with_hash(key, hash);
        auto cit = const_map.find_with_hash(key, hash);
        if (i < 64) {
            REQUIRE(it != map.end());
            REQUIRE(cit != const_map.end());
            CHECK(it->second == static_cast<int>(i));
            CHECK(cit->second == static_cast<int>(i));
        } else {
            CHECK(it == map.end());
            CHECK(cit == const_map.end());
        }
    }
    CHECK(PrehashHasher::calls == 0);
}
} // namespace

TEST_CASE("API contract: find_with_hash uses the supplied hash") {
    prehash_lookup_runtime<emhash5::HashMap<PrehashKey, int, PrehashHasher>>();
    prehash_lookup_runtime<emhash6::HashMap<PrehashKey, int, PrehashHasher>>();
    prehash_lookup_runtime<emhash7::HashMap<PrehashKey, int, PrehashHasher>>();
    prehash_lookup_runtime<emhash8::HashMap<PrehashKey, int, PrehashHasher>>();
    prehash_lookup_runtime<emhash9::HashMap<PrehashKey, int, PrehashHasher>>();
}

template <typename M> void standard_modifier_contract() {
    using key_type = typename M::key_type;
    using iterator = typename M::iterator;
    using const_iterator = typename M::const_iterator;
    using value_type = typename M::value_type;

    static_assert(!std::is_const<key_type>::value, "map key_type must not be const-qualified");
    static_assert(std::is_same<decltype(std::declval<M&>().find(0)), iterator>::value,
                  "find(key) must return iterator");
    static_assert(std::is_same<decltype(std::declval<const M&>().find(0)), const_iterator>::value,
                  "const find(key) must return const_iterator");
    static_assert(std::is_same<decltype(std::declval<M&>().count(0)), typename M::size_type>::value,
                  "count(key) must return size_type");
    static_assert(std::is_same<decltype(std::declval<M&>().contains(0)), bool>::value,
                  "contains(key) must return bool");
    static_assert(std::is_same<decltype(std::declval<M&>().at(0)), typename M::mapped_type&>::value,
                  "at(key) must return mapped_type&");
    static_assert(std::is_same<decltype(std::declval<const M&>().at(0)), const typename M::mapped_type&>::value,
                  "const at(key) must return const mapped_type&");
    static_assert(std::is_same<decltype(std::declval<M&>().erase(0)), typename M::size_type>::value,
                  "erase(key) must return size_type");
    static_assert(std::is_same<decltype(std::declval<M&>()[0]), typename M::mapped_type&>::value,
                  "operator[](key) must return mapped_type&");

    static_assert(
        std::is_same<decltype(std::declval<M&>().insert(std::declval<value_type>())), std::pair<iterator, bool>>::value,
        "insert(value_type) must return pair<iterator, bool>");
    static_assert(has_insert_convertible<M>::value, "insert(P&&) must accept pairs convertible to value_type");
    static_assert(
        std::is_same<decltype(std::declval<M&>().insert(std::declval<const_iterator>(), std::declval<value_type>())),
                     iterator>::value,
        "insert(hint, value) must return iterator");
    static_assert(has_insert_hint_convertible<M>::value, "insert(hint, P&&) must accept convertible pairs");
    static_assert(std::is_same<decltype(std::declval<M&>().emplace(0, 1)), std::pair<iterator, bool>>::value,
                  "emplace(args...) must return pair<iterator, bool>");
    static_assert(has_emplace_value<M>::value, "emplace(value_type) must compile");
    static_assert(has_emplace_piecewise<M>::value, "emplace(piecewise_construct, ...) must compile");
    static_assert(has_erase_range<M>::value, "erase(first, last) must accept a const_iterator range");
    static_assert(
        std::is_same<decltype(std::declval<M&>().erase(std::declval<const_iterator>(), std::declval<const_iterator>())),
                     iterator>::value,
        "erase(first, last) must return iterator");
}

TEST_CASE("API contract: standard lookup and modifier signatures") {
    standard_modifier_contract<map5<int, int>>();
    standard_modifier_contract<map6<int, int>>();
    standard_modifier_contract<map7<int, int>>();
    standard_modifier_contract<map8<int, int>>();
    standard_modifier_contract<map9<int, int>>();
    CHECK(true);
}

TEST_CASE("API contract: standard insert/emplace forms are callable") {
    auto exercise = [](auto& map) {
        using map_type = std::decay_t<decltype(map)>;
        using value_type = typename map_type::value_type;
        auto hint = map.cbegin();

        auto inserted = map.insert(std::pair<short, double>{1, 2.5});
        CHECK(inserted.second);
        CHECK(inserted.first->second == 2);
        auto hinted = map.insert(hint, std::pair<short, double>{2, 3.5});
        CHECK(map.contains(2));
        CHECK(hinted == map.find(2));
        CHECK(hinted != map.end());
        CHECK(map.emplace(value_type{3, 4}).second);
        CHECK(map.emplace(std::piecewise_construct, std::make_tuple(4), std::make_tuple(5)).second);
        CHECK(map.size() == 4);

        auto first = map.cbegin();
        auto last = first;
        ++last;
        CHECK(map.erase(first, last) != map.end());
        CHECK(map.size() == 3);
    };

    map5<int, int> m5;
    map6<int, int> m6;
    map7<int, int> m7;
    map8<int, int> m8;
    map9<int, int> m9;
    exercise(m5);
    exercise(m6);
    exercise(m7);
    exercise(m8);
    exercise(m9);
}

TEST_CASE("API contract: try_emplace zero/one/multi-arg (issue #104)") {
    try_emplace_contract<map5<int, Ctor2>>();
    try_emplace_contract<map6<int, Ctor2>>();
    try_emplace_contract<map7<int, Ctor2>>();
    try_emplace_contract<map8<int, Ctor2>>();
    try_emplace_contract<imap1<int, Ctor2>>();
    try_emplace_contract<imap2<int, Ctor2>>();
    try_emplace_contract<imap3<int, Ctor2>>();
    try_emplace_contract<imap4<int, Ctor2>>();
    CHECK(true);
}

TEST_CASE("API contract: documented deviations") {
    // Only hash_table5 provides the try_emplace(hint, ...) overload.
    static_assert(has_hint_try_emplace<map5<int, int>>::value, "map5 must keep try_emplace(hint, ...)");
    static_assert(!has_hint_try_emplace<map6<int, int>>::value, "map6 has no hint overload (documented)");
    static_assert(!has_hint_try_emplace<map7<int, int>>::value, "map7 has no hint overload (documented)");
    static_assert(!has_hint_try_emplace<map8<int, int>>::value, "map8 has no hint overload (documented)");
    CHECK(true);
}

TEST_CASE("API contract: extended surface (README Feature Matrix)") {
    extended_map_contract<map5<int, int>>();
    extended_map_contract<map6<int, int>>();
    extended_map_contract<map7<int, int>>();
    extended_map_contract<map8<int, int>>();
    extended_map_contract<imap1<int, int>>();
    extended_map_contract<imap2<int, int>>();
    extended_map_contract<imap3<int, int>>();
    extended_map_contract<imap4<int, int>>();
    CHECK(true);
}

TEST_CASE("API contract: extended deviations (try_set/set_get/try_get/hetero)") {
    // set_get/try_set: emhash5 + emhash8 + emilib1-3 only (absent on emhash6/7)
    static_assert(has_set_get<map5<int, int>>::value, "map5 must keep set_get");
    static_assert(has_try_set<map5<int, int>>::value, "map5 must keep try_set (EMH_EXT gate removed)");
    static_assert(has_set_get<map8<int, int>>::value && has_try_set<map8<int, int>>::value,
                  "map8 must keep try_set/set_get");
    static_assert(!has_set_get<map6<int, int>>::value && !has_try_set<map6<int, int>>::value,
                  "map6 has no try_set/set_get (documented)");
    static_assert(!has_set_get<map7<int, int>>::value && !has_try_set<map7<int, int>>::value,
                  "map7 has no try_set/set_get (documented)");
    static_assert(has_set_get3<imap1<int, int>>::value && has_try_set<imap1<int, int>>::value,
                  "emilib1 must keep try_set/set_get (3-arg set_get shape)");
    static_assert(!has_set_get<imap4<int, int>>::value && !has_try_set<imap4<int, int>>::value,
                  "emilib4 has no try_set/set_get (documented)");

    // try_get shapes: uniform since the EMH_EXT gate was removed — emhash5-7 expose
    // both bool try_get(key, out) and ValueT* try_get(key); emhash8 exposes
    // bool try_get(key, out) (the ambiguous hash overload was removed);
    // emilib exposes ValueT* try_get(key).
    static_assert(has_try_get<map5<int, int>>::value, "map5 must keep try_get (EMH_EXT gate removed)");
    static_assert(has_try_get<map6<int, int>>::value, "map6 must keep try_get (EMH_EXT gate removed)");
    static_assert(has_try_get<map7<int, int>>::value, "map7 must keep try_get (EMH_EXT gate removed)");
    {
        using Map8 = map8<int, int>;
        using TryGetBoolFn = bool (Map8::*)(const int&, int&) const;
        const auto fn = static_cast<TryGetBoolFn>(&Map8::try_get);

        Map8 m8;
        int out = 0;
        CHECK_FALSE((m8.*fn)(1, out));
        m8[1] = 42;
        CHECK((m8.*fn)(1, out));
        CHECK(out == 42);

        imap1<int, int> mi1;
        CHECK(mi1.try_get(1) == nullptr);
        mi1[1] = 42;
        CHECK(mi1.try_get(1) != nullptr);
        CHECK(*mi1.try_get(1) == 42);
    }

    // emplace_hint: uniform (emilib implementations accept the hint and ignore it)
    static_assert(has_emplace_hint<map5<int, int>>::value, "map5 must keep emplace_hint");
    static_assert(has_emplace_hint<imap1<int, int>>::value, "emilib1 must keep emplace_hint");
    static_assert(has_emplace_hint<imap2<int, int>>::value, "emilib2 must keep emplace_hint");
    static_assert(has_emplace_hint<imap3<int, int>>::value, "emilib3 must keep emplace_hint");
    static_assert(has_emplace_hint<imap4<int, int>>::value, "emilib4 must keep emplace_hint");

    // heterogeneous erase: only emhash8 with a transparent hasher+equality.
    // (emhash6/7 open-template find/erase appear viable to decltype but their
    // bodies fail with non-transparent equality - body failures are not
    // SFINAE-observable. emhash5's erase is a plain overload set, so its
    // negative is properly detectable.)
    using HeteroMap8 = emhash8::HashMap<std::string, int, emhash8::string_hash, std::equal_to<>>;
    static_assert(has_hetero_find<HeteroMap8>::value && has_hetero_erase<HeteroMap8>::value,
                  "emhash8 + string_hash must keep heterogeneous lookup/erase");
    static_assert(!has_hetero_erase<map5<std::string, int, emhash8::string_hash>>::value,
                  "emhash5 has no heterogeneous erase even with a transparent hasher (documented)");

    // heterogeneous lookup side is uniform for find/contains/count: with a
    // compatible hasher+equality every implementation's open templates compile
    // for string_view keys (emilib4 explicitly pinned by the runtime matrix).
    struct TransparentHash {
        using is_transparent = void;
        size_t operator()(const std::string& s) const noexcept { return std::hash<std::string>{}(s); }
        size_t operator()(const std::string_view& sv) const noexcept { return std::hash<std::string_view>{}(sv); }
    };
    using HeteroMap4 = emilib4::HashMap<std::string, int, TransparentHash, std::equal_to<>>;
    static_assert(has_hetero_find<HeteroMap4>::value, "emilib4 find must work heterogeneously with a transparent hash");
    static_assert(!has_hetero_erase<HeteroMap4>::value,
                  "emilib4 has no heterogeneous erase (emhash8 only, documented)");

    // get_or_return_default was removed from all map implementations (EMH_EXT
    // cleanup); LRU containers keep their own copy.
    static_assert(!has_gord<map5<int, int>>::value && !has_gord<map6<int, int>>::value &&
                      !has_gord<map7<int, int>>::value && !has_gord<map8<int, int>>::value,
                  "get_or_return_default must stay removed from emhash5-8");

    // The ambiguous pointer-form try_get(key, uint64_t key_hash) overload was
    // REMOVED from emhash8: for integral value types it made
    // try_get(key, val) an ambiguous call (the value lvalue converts to
    // uint64_t). The 3-arg try_get(key, val, hash) and the plain 2-arg forms
    // remain; pin the removal so it cannot silently come back.
    static_assert(!has_try_get_hash<map8<int, int>>::value, "ambiguous try_get(key, hash) must stay removed");
    static_assert(has_try_get<map8<int, int>>::value, "plain try_get(key, out) must remain");

    // emilib raw-bucket _erase(size_t) is private: a bare int argument would
    // silently convert to a bucket index and erase the wrong element.
    static_assert(!has_raw_bucket_erase<imap1<int, int>>::value && !has_raw_bucket_erase<imap2<int, int>>::value &&
                      !has_raw_bucket_erase<imap3<int, int>>::value && !has_raw_bucket_erase<iset2<int>>::value &&
                      !has_raw_bucket_erase<iset3<int>>::value,
                  "raw-bucket _erase(size_t) must stay private");

    // emilib range insert/ctor are constrained to real iterators:
    // insert(3, 4) must be a compile error, not int-as-iterator UB.
    static_assert(!has_insert_two_ints<imap1<int, int>>::value && !has_insert_two_ints<imap2<int, int>>::value &&
                      !has_insert_two_ints<imap3<int, int>>::value && !has_insert_two_ints<imap4<int, int>>::value &&
                      !has_insert_two_ints<iset3<int>>::value,
                  "range insert must reject non-iterator arguments");

    // emilib2 set gained the range constructor (emilib3 already had it)
    static_assert(has_range_ctor<iset2<int>>::value && has_range_ctor<iset3<int>>::value,
                  "emilib sets must provide the (first, last) range constructor");

    // emilib1-3 map API parity: load-factor constructors, min_load_factor,
    // insert_unique2 and dump_statics are available on all three map variants.
    static_assert(has_ctor_load_factor<imap1<int, int>>::value && has_ctor_load_factor<imap2<int, int>>::value &&
                      has_ctor_load_factor<imap3<int, int>>::value,
                  "emilib1-3 maps must accept (n, load_factor) construction");
    static_assert(has_ctor_load_factor_alloc<imap1<int, int>>::value &&
                      has_ctor_load_factor_alloc<imap2<int, int>>::value &&
                      has_ctor_load_factor_alloc<imap3<int, int>>::value,
                  "emilib1-3 maps must accept (n, load_factor, alloc) construction");
    static_assert(has_min_load_factor<imap1<int, int>>::value && has_min_load_factor<imap2<int, int>>::value &&
                      has_min_load_factor<imap3<int, int>>::value,
                  "emilib1-3 maps must provide min_load_factor()");
    static_assert(has_insert_unique2<imap1<int, int>>::value && has_insert_unique2<imap2<int, int>>::value &&
                      has_insert_unique2<imap3<int, int>>::value,
                  "emilib1-3 maps must provide insert_unique2()");
    static_assert(has_dump_statics<imap1<int, int>>::value && has_dump_statics<imap2<int, int>>::value &&
                      has_dump_statics<imap3<int, int>>::value,
                  "emilib1-3 maps must provide dump_statics()");
    {
        imap1<int, int> m1(64, 0.8f);
        imap2<int, int> m2(64, 0.8f, imap2<int, int>::allocator_type{});
        imap3<int, int> m3;
        CHECK(m1.min_load_factor() > 0.0f);
        CHECK(m1.min_load_factor() < 1.0f);
        CHECK(m1.insert_unique2(1, 10) < m1.bucket_count());
        CHECK(m2.insert_unique2(2, 20) < m2.bucket_count());
        CHECK(m3.insert_unique2(3, 30) < m3.bucket_count());
        CHECK(m1.at(1) == 10);
        CHECK(m2.at(2) == 20);
        CHECK(m3.at(3) == 30);
    }
    CHECK(true);
}

TEST_CASE("API contract: heterogeneous lookup matrix") {
    using H5 = emhash5::HashMap<std::string, int, TransparentStringHash, std::equal_to<>>;
    using H6 = emhash6::HashMap<std::string, int, TransparentStringHash, std::equal_to<>>;
    using H7 = emhash7::HashMap<std::string, int, TransparentStringHash, std::equal_to<>>;
    using H8 = emhash8::HashMap<std::string, int, emhash8::string_hash, std::equal_to<>>;
    using H9 = emhash9::HashMap<std::string, int, emhash9::string_hash, std::equal_to<>>;
    using I1 = emilib1::HashMap<std::string, int, TransparentStringHash, std::equal_to<>>;
    using I2 = emilib2::HashMap<std::string, int, TransparentStringHash, std::equal_to<>>;
    using I3 = emilib3::HashMap<std::string, int, TransparentStringHash, std::equal_to<>>;
    using I4 = emilib4::HashMap<std::string, int, TransparentStringHash, std::equal_to<>>;

    // find/contains/count: open templates on all nine maps.
#define EMH_HETERO_FIND_ROW(M)                                                                                         \
    static_assert(has_hetero_find<M>::value, #M " must accept string_view in find");                                   \
    static_assert(                                                                                                     \
        std::is_same<decltype(std::declval<M&>().contains(std::declval<const std::string_view&>())), bool>::value,     \
        #M " must accept string_view in contains");                                                                    \
    static_assert(std::is_convertible<decltype(std::declval<M&>().count(std::declval<const std::string_view&>())),     \
                                      size_t>::value,                                                                  \
                  #M " must accept string_view in count")
    EMH_HETERO_FIND_ROW(H5);
    EMH_HETERO_FIND_ROW(H6);
    EMH_HETERO_FIND_ROW(H7);
    EMH_HETERO_FIND_ROW(H8);
    EMH_HETERO_FIND_ROW(H9);
    EMH_HETERO_FIND_ROW(I1);
    EMH_HETERO_FIND_ROW(I2);
    EMH_HETERO_FIND_ROW(I3);
    EMH_HETERO_FIND_ROW(I4);
#undef EMH_HETERO_FIND_ROW

    // at(): emhash5-9 and emilib1-4 all accept a compatible key now.
#define EMH_HETERO_AT_ROW(M) static_assert(has_hetero_at<M>::value, #M " must accept string_view in at")
    EMH_HETERO_AT_ROW(H5);
    EMH_HETERO_AT_ROW(H6);
    EMH_HETERO_AT_ROW(H7);
    EMH_HETERO_AT_ROW(H8);
    EMH_HETERO_AT_ROW(H9);
    EMH_HETERO_AT_ROW(I1);
    EMH_HETERO_AT_ROW(I2);
    EMH_HETERO_AT_ROW(I3);
    EMH_HETERO_AT_ROW(I4);
#undef EMH_HETERO_AT_ROW

    // erase(key): constrained heterogeneous forms on emhash8/9; emhash6/7's
    // open template also accepts compatible keys. emhash5 and emilib1-4 are
    // exact-key only.
    static_assert(!has_hetero_erase<H5>::value, "map5 has no heterogeneous erase");
    static_assert(has_hetero_erase<H6>::value, "map6 erase is an open template (documented limitation)");
    static_assert(has_hetero_erase<H7>::value, "map7 erase is an open template (documented limitation)");
    static_assert(has_hetero_erase<H8>::value, "map8 must keep heterogeneous erase");
    static_assert(has_hetero_erase<H9>::value, "map9 must keep heterogeneous erase");
    static_assert(has_hetero_equal_range<H9>::value, "map9 must keep heterogeneous equal_range");
    static_assert(!has_hetero_erase<I1>::value && !has_hetero_erase<I2>::value && !has_hetero_erase<I3>::value &&
                      !has_hetero_erase<I4>::value,
                  "emilib maps take the exact key_type in erase(key)");

    // Pointer-form try_get is available on emhash8/9 and emilib1-4. The
    // bool+out form is exact-key on emhash5-7 and templated on emhash8.
    static_assert(!has_hetero_ptr_try_get<H5>::value && !has_hetero_ptr_try_get<H6>::value &&
                      !has_hetero_ptr_try_get<H7>::value,
                  "map5-7 only have exact-key try_get(key, out)");
    static_assert(!has_hetero_ref_try_get<H5>::value && !has_hetero_ref_try_get<H6>::value &&
                      !has_hetero_ref_try_get<H7>::value,
                  "map5-7 bool+out try_get takes const key_type& (documented)");
    static_assert(has_hetero_ref_try_get<H8>::value, "map8 accepts a compatible key in try_get(key, out)");
    static_assert(has_hetero_ptr_try_get<H8>::value && has_hetero_ptr_try_get<H9>::value,
                  "map8/9 must accept string_view in pointer-form try_get");
    static_assert(has_hetero_ptr_try_get<I1>::value && has_hetero_ptr_try_get<I2>::value &&
                      has_hetero_ptr_try_get<I3>::value && has_hetero_ptr_try_get<I4>::value,
                  "emilib1-4 must accept string_view in pointer-form try_get");

    // Runtime check: the heterogeneous path must find and erase the same
    // elements, not merely compile through a temporary KeyT.
    H9 h9;
    CHECK(h9.emplace("alpha", 1).second);
    CHECK(h9.emplace("beta", 2).second);
    CHECK(h9.at(std::string_view("alpha")) == 1);
    auto er = h9.equal_range(std::string_view("beta"));
    REQUIRE(er.first != h9.end());
    CHECK(er.first->second == 2);
    CHECK(++er.first == er.second);
    CHECK(h9.contains(std::string_view("beta")));
    CHECK(h9.erase(std::string_view("alpha")) == 1);
    CHECK(h9.find(std::string_view("alpha")) == h9.end());

    H6 h6;
    CHECK(h6.emplace("alpha", 1).second);
    CHECK(h6.at(std::string_view("alpha")) == 1);
    CHECK(h6.erase(std::string_view("alpha")) == 1);
    CHECK(h6.empty());

    // Negative SFINAE: a hasher that only accepts the exact key_type must not
    // expose emhash9's heterogeneous lookup/at/erase/equal_range overloads,
    // even though std::string_view could explicitly convert to std::string.
    using H9ExactHash = emhash9::HashMap<std::string, int, std::hash<std::string>, std::equal_to<>>;
    static_assert(!has_hetero_find<H9ExactHash>::value, "map9 find must be constrained by hasher invocability");
    static_assert(!has_hetero_at<H9ExactHash>::value, "map9 at must be constrained by hasher invocability");
    static_assert(!has_hetero_erase<H9ExactHash>::value, "map9 erase must be constrained by hasher invocability");
    static_assert(!has_hetero_equal_range<H9ExactHash>::value,
                  "map9 equal_range must be constrained by hasher invocability");

    // emhash8 requires BOTH hash and equality to opt into transparency.
    using OpaqueEq8 = emhash8::HashMap<std::string, int, emhash8::string_hash, std::equal_to<std::string>>;
    static_assert(!has_hetero_erase<OpaqueEq8>::value,
                  "map8 heterogeneous erase requires an is_transparent equality comparator");

    CHECK(true);
}

TEST_CASE("API contract: sets basic surface") {
    set_core_contract<set2<int>>();
    set_core_contract<set4<int>>();
    set_core_contract<set8<int>>();
    set_core_contract<iset2<int>>();
    set_core_contract<iset3<int>>();
    CHECK(true);
}

TEST_CASE("API contract: inspectors, erase shape and iterator category") {
    // hash_function()/key_eq() accessors: uniform on all maps and all sets
    static_assert(has_hash_function<map5<int, int>>::value && has_key_eq<map5<int, int>>::value,
                  "map5 must keep hash_function/key_eq");
    static_assert(has_hash_function<map6<int, int>>::value && has_key_eq<map6<int, int>>::value,
                  "map6 must keep hash_function/key_eq");
    static_assert(has_hash_function<map7<int, int>>::value && has_key_eq<map7<int, int>>::value,
                  "map7 must keep hash_function/key_eq");
    static_assert(has_hash_function<map8<int, int>>::value && has_key_eq<map8<int, int>>::value,
                  "map8 must keep hash_function/key_eq");
    static_assert(has_hash_function<imap1<int, int>>::value && has_key_eq<imap1<int, int>>::value,
                  "emilib1 must keep hash_function/key_eq");
    static_assert(has_hash_function<imap2<int, int>>::value && has_key_eq<imap2<int, int>>::value,
                  "emilib2 must keep hash_function/key_eq");
    static_assert(has_hash_function<imap3<int, int>>::value && has_key_eq<imap3<int, int>>::value,
                  "emilib3 must keep hash_function/key_eq");
    static_assert(has_hash_function<imap4<int, int>>::value && has_key_eq<imap4<int, int>>::value,
                  "emilib4 must keep hash_function/key_eq");
    static_assert(has_hash_function<set2<int>>::value && has_key_eq<set2<int>>::value,
                  "set2 must keep hash_function/key_eq");
    static_assert(has_hash_function<set4<int>>::value && has_key_eq<set4<int>>::value,
                  "set4 must keep hash_function/key_eq");
    static_assert(has_hash_function<set8<int>>::value && has_key_eq<set8<int>>::value,
                  "set8 must keep hash_function/key_eq");
    static_assert(has_hash_function<iset2<int>>::value && has_key_eq<iset2<int>>::value,
                  "emilib2 set must keep hash_function/key_eq");
    static_assert(has_hash_function<iset3<int>>::value && has_key_eq<iset3<int>>::value,
                  "emilib3 set must keep hash_function/key_eq");

    // erase(it) return shape: uniform — every map/set returns the next iterator
    static_assert(erase_it_returns_iterator<map5<int, int>>::value, "map5 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<map6<int, int>>::value, "map6 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<map7<int, int>>::value, "map7 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<map8<int, int>>::value, "map8 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<imap1<int, int>>::value, "emilib1 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<imap2<int, int>>::value, "emilib2 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<imap3<int, int>>::value, "emilib3 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<imap4<int, int>>::value, "emilib4 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<set2<int>>::value, "set2 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<set4<int>>::value, "set4 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<set8<int>>::value, "set8 erase(it) must return iterator");
    static_assert(erase_it_returns_iterator<iset2<int>>::value, "emilib2 set erase(it) returns iterator");
    static_assert(erase_it_returns_iterator<iset3<int>>::value, "emilib3 set erase(it) returns iterator");

    // iterator category: bidirectional only on emhash8 map/set, forward elsewhere
    static_assert(bidirectional_iterator<map8<int, int>>::value, "map8 iterators must stay bidirectional");
    static_assert(!bidirectional_iterator<map5<int, int>>::value, "map5 iterators are forward (documented)");
    static_assert(!bidirectional_iterator<map6<int, int>>::value, "map6 iterators are forward (documented)");
    static_assert(!bidirectional_iterator<map7<int, int>>::value, "map7 iterators are forward (documented)");
    static_assert(!bidirectional_iterator<imap1<int, int>>::value, "emilib1 iterators are forward (documented)");
    static_assert(!bidirectional_iterator<imap2<int, int>>::value, "emilib2 iterators are forward (documented)");
    static_assert(!bidirectional_iterator<imap3<int, int>>::value, "emilib3 iterators are forward (documented)");
    static_assert(!bidirectional_iterator<imap4<int, int>>::value, "emilib4 iterators are forward (documented)");
    static_assert(bidirectional_iterator<set8<int>>::value, "set8 iterators must stay bidirectional");
    static_assert(!bidirectional_iterator<set2<int>>::value, "set2 iterators are forward (documented)");
    static_assert(!bidirectional_iterator<set4<int>>::value, "set4 iterators are forward (documented)");
    static_assert(!bidirectional_iterator<iset2<int>>::value, "emilib2 set iterators are forward (documented)");
    static_assert(!bidirectional_iterator<iset3<int>>::value, "emilib3 set iterators are forward (documented)");
    CHECK(true);
}
