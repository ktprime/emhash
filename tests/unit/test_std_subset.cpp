// Standard-only surface: compiling with EMH_NO_NONSTD_API must hide every
// extension std::unordered_map does not have while leaving the standard API
// (and the portable precomputed-hash lookup) intact.
//
// Absence is asserted with detection idioms, so re-exposing an extension under
// the macro fails here instead of silently drifting from the documentation.
#define EMH_NO_NONSTD_API

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "emhash/hash_table5.hpp"
#include "emhash/hash_table6.hpp"
#include "emhash/hash_table7.hpp"
#include "emhash/hash_table8.hpp"
#include "emhash/hash_table9.hpp"
#include "emilib/emihmap1.hpp"
#include "emilib/emihmap2.hpp"
#include "emilib/emihmap3.hpp"

#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>

#define EMH_COMPILES(name, expr)                                                                                       \
    template <typename M, typename = void> struct name : std::false_type {};                                           \
    template <typename M> struct name<M, std::void_t<decltype(expr)>> : std::true_type {}

// Hidden extensions.
EMH_COMPILES(has_try_get, std::declval<M&>().try_get(0));
EMH_COMPILES(has_try_get_out, std::declval<M&>().try_get(0, std::declval<typename M::mapped_type&>()));
EMH_COMPILES(has_set_get, std::declval<M&>().set_get(0, 0));
EMH_COMPILES(has_set_get_out, std::declval<M&>().set_get(0, 0, std::declval<typename M::mapped_type&>()));
EMH_COMPILES(has_try_set, std::declval<M&>().try_set(0, 0));
EMH_COMPILES(has_insert_unique, std::declval<M&>().insert_unique(0, 0));
EMH_COMPILES(has_insert_unique2, std::declval<M&>().insert_unique2(0, 0));
EMH_COMPILES(has_emplace_unique, std::declval<M&>().emplace_unique(0, 0));
EMH_COMPILES(has_find_hash, std::declval<M&>().find(0, std::declval<uint64_t>()));
EMH_COMPILES(has_at_hash, std::declval<M&>().at(0, std::declval<uint64_t>()));
EMH_COMPILES(has_count_hash, std::declval<M&>().count(0, std::declval<uint64_t>()));
EMH_COMPILES(has_contains_hash, std::declval<M&>().contains(0, std::declval<uint64_t>()));
EMH_COMPILES(has_try_get_hash,
             std::declval<M&>().try_get(0, std::declval<typename M::mapped_type&>(), std::declval<uint64_t>()));

// Kept: the standard surface.
EMH_COMPILES(has_hash, std::declval<const M&>().hash(0));
EMH_COMPILES(has_find_with_hash, std::declval<M&>().find_with_hash(0, std::declval<uint64_t>()));
EMH_COMPILES(has_insert_convertible, std::declval<M&>().insert(std::declval<std::pair<short, double>>()));
EMH_COMPILES(has_insert_hint, std::declval<M&>().insert(std::declval<typename M::const_iterator>(),
                                                        std::declval<typename M::value_type>()));
EMH_COMPILES(has_erase_range, std::declval<M&>().erase(std::declval<typename M::const_iterator>(),
                                                       std::declval<typename M::const_iterator>()));
EMH_COMPILES(has_emplace_piecewise,
             std::declval<M&>().emplace(std::piecewise_construct, std::make_tuple(0), std::make_tuple(0)));

template <typename M> void check_contract(const char* name) {
    using key_type = typename M::key_type;
    using value_type = typename M::value_type;
    INFO("map: " << name);

    static_assert(std::is_same<typename M::key_type, int>::value, "this check instantiates int-keyed maps only");

    static_assert(!has_try_get<M>::value, "try_get must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_try_get_out<M>::value, "try_get(key, out) must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_set_get<M>::value, "set_get must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_set_get_out<M>::value, "set_get(key, val, old) must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_try_set<M>::value, "try_set must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_insert_unique<M>::value, "insert_unique must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_insert_unique2<M>::value, "insert_unique2 must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_emplace_unique<M>::value, "emplace_unique must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_find_hash<M>::value, "legacy find(key, hash) must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_at_hash<M>::value, "at(key, hash) must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_count_hash<M>::value, "count(key, hash) must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_contains_hash<M>::value, "contains(key, hash) must be hidden by EMH_NO_NONSTD_API");
    static_assert(!has_try_get_hash<M>::value, "try_get(key, out, hash) must be hidden by EMH_NO_NONSTD_API");

    static_assert(has_insert_convertible<M>::value, "insert(P&&) must accept pairs convertible to value_type");
    static_assert(has_insert_hint<M>::value, "insert(hint, value) must stay available");
    static_assert(has_erase_range<M>::value, "erase(first, last) must stay available");
    static_assert(has_emplace_piecewise<M>::value, "emplace(piecewise_construct, ...) must stay available");

    M map;
    CHECK(map.emplace(key_type(1), 10).second);
    CHECK(map.insert(value_type(key_type(2), 20)).second);
    auto hinted = map.insert(map.cbegin(), value_type(key_type(3), 30));
    CHECK(hinted != map.end());
    CHECK(map.insert_or_assign(key_type(4), 40).second);

    CHECK(map.size() == 4);
    CHECK(map.find(key_type(1)) != map.end());
    CHECK(map.find(key_type(1))->second == 10);
    CHECK(map.contains(key_type(2)));
    CHECK(map.count(key_type(3)) == 1);
    CHECK(map.at(key_type(4)) == 40);
    CHECK(map.count(key_type(99)) == 0);

    auto converted = map.insert(std::pair<short, double>{6, 6.5});
    REQUIRE(converted.second);
    CHECK(converted.first->second == 6);
    CHECK(map.emplace(value_type(key_type(7), 70)).second);
    CHECK(map.emplace(std::piecewise_construct, std::make_tuple(key_type(8)), std::make_tuple(80)).second);
    CHECK(map.size() == 7);

    CHECK(map.erase(key_type(4)) == 1);
    auto after_one = map.erase(map.cbegin());
    CHECK(after_one != map.end());
    auto after_range = map.erase(map.cbegin(), map.cend());
    CHECK(after_range == map.end());
    CHECK(map.empty());

    map[key_type(5)] = 50;
    CHECK(map.at(key_type(5)) == 50);

    const M& const_map = map;
    CHECK(const_map.find(key_type(5)) != const_map.end());
    CHECK(const_map.at(key_type(5)) == 50);
}

template <typename M> void check_prehash(const char* name) {
    INFO("map: " << name);
    static_assert(has_hash<M>::value, "hash(key) must stay available");
    static_assert(has_find_with_hash<M>::value, "find_with_hash(key, hash) must stay available");

    M map;
    static_cast<void>(map.emplace(1, 10));
    const auto h = map.hash(1);
    auto it = map.find_with_hash(1, h);
    REQUIRE(it != map.end());
    CHECK(it->second == 10);
}

template <typename M> void check_copies_and_merge() {
    using key_type = typename M::key_type;

    M a;
    M b;
    CHECK(a.emplace(key_type(1), 1).second);
    CHECK(b.emplace(key_type(1), 99).second); // duplicate key stays in b
    CHECK(b.emplace(key_type(2), 2).second);

    a.merge(b);
    CHECK(a.size() == 2);
    CHECK(a.at(key_type(1)) == 1);
    CHECK(a.at(key_type(2)) == 2);
    CHECK(b.size() == 1);
    CHECK(b.at(key_type(1)) == 99);

    M copy(a);
    CHECK(copy == a);

    M assigned;
    assigned = a;
    CHECK(assigned == a);

    M moved(std::move(copy));
    CHECK(moved == a);
}

TEST_CASE("std-only mode: extensions are hidden and std API works") {
    check_contract<emhash5::HashMap<int, int>>("emhash5");
    check_contract<emhash6::HashMap<int, int>>("emhash6");
    check_contract<emhash7::HashMap<int, int>>("emhash7");
    check_contract<emhash8::HashMap<int, int>>("emhash8");
    check_contract<emhash9::HashMap<int, int>>("emhash9");
    check_contract<emilib1::HashMap<int, int>>("emilib1");
    check_contract<emilib2::HashMap<int, int>>("emilib2");
    check_contract<emilib3::HashMap<int, int>>("emilib3");
}

TEST_CASE("std-only mode: portable precomputed-hash lookup stays available") {
    check_prehash<emhash5::HashMap<int, int>>("emhash5");
    check_prehash<emhash6::HashMap<int, int>>("emhash6");
    check_prehash<emhash7::HashMap<int, int>>("emhash7");
    check_prehash<emhash8::HashMap<int, int>>("emhash8");
    check_prehash<emhash9::HashMap<int, int>>("emhash9");
}

TEST_CASE("std-only mode: copy, move and merge keep working") {
    check_copies_and_merge<emhash5::HashMap<int, int>>();
    check_copies_and_merge<emhash6::HashMap<int, int>>();
    check_copies_and_merge<emhash7::HashMap<int, int>>();
    check_copies_and_merge<emhash8::HashMap<int, int>>();
    check_copies_and_merge<emhash9::HashMap<int, int>>();
    check_copies_and_merge<emilib1::HashMap<int, int>>();
    check_copies_and_merge<emilib2::HashMap<int, int>>();
    check_copies_and_merge<emilib3::HashMap<int, int>>();
}

TEST_CASE("std-only mode: string keys keep the portable precomputed-hash lookup") {
    emhash5::HashMap<std::string, int> m5;
    m5.emplace("key", 5);
    auto it5 = m5.find_with_hash("key", m5.hash("key"));
    REQUIRE(it5 != m5.end());
    CHECK(it5->second == 5);

    emhash8::HashMap<std::string, int> m8;
    m8.emplace("key", 8);
    auto it8 = m8.find_with_hash("key", m8.hash("key"));
    REQUIRE(it8 != m8.end());
    CHECK(it8->second == 8);

    emhash9::HashMap<std::string, int> m9;
    m9.emplace("key", 9);
    auto it9 = m9.find_with_hash("key", m9.hash("key"));
    REQUIRE(it9 != m9.end());
    CHECK(it9->second == 9);
}
