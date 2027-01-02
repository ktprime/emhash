// File revision: 1.7.4 (not the emhash library release version; see VERSION)
// https://github.com/ktprime/emhash/blob/master/hash_table8.hpp
//
// Licensed under the MIT License <http://opensource.org/licenses/MIT>.
// SPDX-License-Identifier: MIT
// Copyright (c) 2021-2027 Huang Yuanbing & bailuzhou AT 163.com
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE

/// @file hash_table8.hpp
/// @brief Split-index + dense-pairs open addressing hash map (emhash8)
/// @note File revision 1.7.4; the library release version is in emhash/version.hpp
/// @copyright Copyright (c) 2021-2027 Huang Yuanbing

#pragma once

#ifdef __has_include
#if __has_include("config.hpp")
#include "config.hpp"
#elif __has_include("emhash/config.hpp")
#include "emhash/config.hpp"
#endif
#else
#include "config.hpp"
#endif

#include <cstring>
#include <string>
#include <string_view>
#include <cstdlib>
#include <stdexcept>
#include <type_traits>
#include <cassert>
#include <utility>
#include <cstdint>
#include <functional>
#include <iterator>
#include <algorithm>
#include <memory>

#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
#include <xmmintrin.h>
#elif _WIN32 && defined(_M_ARM64)
#include <intrin.h>
#endif

// Hash fixed-size (8 / 12 / 16 byte) trivially copyable keys by their raw bytes
// with the built-in wyhash, which reads such keys as 4-byte words so a lookup
// right after the key was written field by field avoids store-forwarding stalls
// (146 -> 40 cycles for a 12-byte key; martinus/unordered_dense #311). The HashT
// argument is ignored for such keys.
//
// ONLY enable when key equality is raw byte equality: a type whose operator==
// ignores any byte (string_view-like handles, normalized structs) must not use
// it. Off by default, matching EMH_INT_HASH / EMH_WYHASH_HASH; build with
// -DEMH_POD_HASH=1 to enable.
#ifndef EMH_POD_HASH
#define EMH_POD_HASH 0
#endif

// Defined when this header provides hash()-precomputed lookup overloads
// (find/contains/count/at/try_get/erase taking a key hash from map.hash(key)).
#define EMH_HASH_LOOKUP 1

#undef EMH_NEW
#undef EMH_EMPTY
#undef EMH_EQHASH
#define EMH_EQHASH(n, key_hash) ((static_cast<size_type>(key_hash) & ~_mask) == (_index[n].slot & ~_mask))
// #define EMH_EQHASH(n, key_hash) ((size_type)(key_hash - _index[n].slot) & ~_mask) == 0
#define EMH_NEW(key, val, bucket, key_hash)                                                                            \
    emh_construct_noexcept([&] { new (_pairs + _num_filled) value_type(key, val); });                                  \
    _etail = bucket;                                                                                                   \
    _index[bucket] = {bucket, _num_filled++ | (static_cast<size_type>(key_hash) & ~_mask)}

namespace emhash8 {

// ---------------------------------------------------------------------------
// Heterogeneous lookup support (std::string keys looked up as std::string_view
// / const char* without constructing a temporary std::string)
// ---------------------------------------------------------------------------

// keys that hash and compare by CONTENT
template <typename T> struct is_char_pointer : std::false_type {};
template <> struct is_char_pointer<const char*> : std::true_type {};
template <> struct is_char_pointer<char*> : std::true_type {};

template <typename T> struct is_char_array : std::false_type {};
template <size_t N> struct is_char_array<char[N]> : std::true_type {};
template <size_t N> struct is_char_array<const char[N]> : std::true_type {};

template <typename T>
struct is_string_family
    : std::bool_constant<std::is_same<T, std::string>::value || std::is_same<T, std::string_view>::value ||
                         is_char_pointer<T>::value || is_char_array<T>::value> {};

// the C++20 unordered-container convention: heterogeneous lookup is enabled
// when BOTH the hasher and the equality carry is_transparent
template <typename T, typename = void> struct has_is_transparent : std::false_type {};
template <typename T> struct has_is_transparent<T, std::void_t<typename T::is_transparent>> : std::true_type {};

// A transparent, avalanching hash for string-family keys. Pair it with
// std::equal_to<> to get heterogeneous lookup out of the box:
//   emhash8::HashMap<std::string, int, emhash8::string_hash, std::equal_to<>>
// All three key forms hash the same bytes the same way, which is the
// consistency contract the map's heterogeneous lookups rely on.
// NB: with -DEMH_WYHASH_HASH=1 the map hashes string-family keys with its own
// wyhashstr pipeline and never calls HashT for them, so this functor's value
// may differ from map.hash(); the within-map consistency is what matters.
struct string_hash {
    using is_transparent = void;
    size_t operator()(const char* s) const noexcept { return emh_wyhash(s, strlen(s), 0); }
    size_t operator()(std::string_view sv) const noexcept { return emh_wyhash(sv.data(), sv.size(), 0); }
    size_t operator()(const std::string& s) const noexcept { return emh_wyhash(s.data(), s.size(), 0); }
};

// A stand-in hasher that is never invoked: with EMH_POD_HASH, a fixed-size
// (8/12/16 byte) trivially copyable key is hashed by its bytes inside hash_key()
// and HashT is bypassed -- but the map still needs a well-formed, constructible
// HashT member to hold, and std::hash<K> for such K usually is not one.
struct pod_hash_stub {
    template <typename T> constexpr size_t operator()(const T&) const noexcept { return 0; }
};

// The default hasher: std::hash, except with EMH_POD_HASH for fixed-size
// trivially copyable keys, where only the stub above compiles.
namespace detail_pod {
template <typename KeyT>
using default_hash_t =
    std::conditional_t<EMH_POD_HASH && !std::is_integral<KeyT>::value && !std::is_same<KeyT, std::string>::value &&
                           std::is_trivially_copyable<KeyT>::value &&
                           (sizeof(KeyT) == 8 || sizeof(KeyT) == 12 || sizeof(KeyT) == 16),
                       pod_hash_stub, std::hash<KeyT>>;
} // namespace detail_pod

struct DefaultPolicy {
    static constexpr float load_factor = 0.80f;
    static constexpr float min_load_factor = 0.20f;
    static constexpr size_t cacheline_size = 64U;
};

/// @brief High-performance hash map with split index + dense pairs layout.
///
/// emhash8 uses a two-array design:
/// - `_index[]` maps buckets to slots via linked-bucket chains
/// - `_pairs[]` stores key-value pairs in a dense, packed array
///
/// This layout provides extremely fast iteration (sequential scan of `_pairs`)
/// and is ideal for complex/large key or value types.
///
/// @tparam KeyT    Key type
/// @tparam ValueT  Mapped value type
/// @tparam HashT   Hash functor (default: std::hash<KeyT>)
/// @tparam EqT     Key equality functor (default: std::equal_to<KeyT>)
/// @tparam AllocT  Allocator type (default: std::allocator<std::pair<KeyT, ValueT>>)
/// @tparam Policy  Configuration policy (default: DefaultPolicy)
///
/// @note Header-only: just `#include "emhash/hash_table8.hpp"` and use `emhash8::HashMap`.
/// @note Not thread-safe. Concurrent read-only access is safe.
template <typename KeyT, typename ValueT, typename HashT = detail_pod::default_hash_t<KeyT>,
          typename EqT = std::equal_to<KeyT>, typename AllocT = std::allocator<std::pair<KeyT, ValueT>>,
          typename Policy = DefaultPolicy>
class HashMap {
    static_assert(std::is_copy_constructible<KeyT>::value || std::is_move_constructible<KeyT>::value,
                  "KeyT must be copy-constructible or move-constructible");
    static_assert(std::is_copy_constructible<ValueT>::value || std::is_move_constructible<ValueT>::value,
                  "ValueT must be copy-constructible or move-constructible");
    static_assert(std::is_invocable_v<HashT, const KeyT&>, "HashT must be callable with const KeyT&");
    static_assert(std::is_invocable_v<EqT, const KeyT&, const KeyT&>,
                  "EqT must be callable with (const KeyT&, const KeyT&)");

#ifndef EMH_DEFAULT_LOAD_FACTOR
    constexpr static float EMH_DEFAULT_LOAD_FACTOR = 0.80f;
#endif
    constexpr static float EMH_MIN_LOAD_FACTOR = 0.25f; //< 0.5
#ifndef EMH_CACHE_LINE_SIZE
    constexpr static uint32_t EMH_CACHE_LINE_SIZE = 64;
#endif

public:
    using htype = HashMap<KeyT, ValueT, HashT, EqT, AllocT, Policy>;
    using value_type = std::pair<KeyT, ValueT>;
    using key_type = KeyT;
    using mapped_type = ValueT;

#if defined(EMH_SMALL_TYPE)
    using size_type = uint16_t;
#elif defined(EMH_SIZE_TYPE) && EMH_SIZE_TYPE != 0
    using size_type = uint64_t;
#else
    using size_type = uint32_t;
#endif

    using hasher = HashT;
    using key_equal = EqT;
    using allocator_type = AllocT;

    constexpr static size_type INACTIVE = size_type(-1);
    constexpr static size_type EAD = 2;
    // Extra slots reserved beyond _num_filled to avoid immediate rehash on next insert
    constexpr static size_type RESERVE_SLOTS = 2;
    // Extra capacity buffer for pairs allocation (prevents frequent realloc on growth)
    constexpr static size_type PAIRS_CAPACITY_BUFFER = 4;

    struct Index {
        size_type next;
        size_type slot;
    };

    using PairAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<value_type>;
    using PairAllocTraits = std::allocator_traits<PairAlloc>;
    using IndexAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<Index>;
    using IndexAllocTraits = std::allocator_traits<IndexAlloc>;

    template <bool IsConst, typename HashMapType> class hashmap_iterator {
    public:
        using iterator_category = std::bidirectional_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = typename HashMapType::value_type;
        using reference = std::conditional_t<IsConst, const value_type&, value_type&>;
        using pointer = std::conditional_t<IsConst, const value_type*, value_type*>;
        using hash_map_type = std::conditional_t<IsConst, const HashMapType, HashMapType>;

        constexpr hashmap_iterator() noexcept : kv_(nullptr) {}
        constexpr hashmap_iterator(pointer kv) noexcept : kv_(kv) {}
        constexpr hashmap_iterator(hash_map_type* hash_map, size_type bucket) noexcept
            : kv_(hash_map->_pairs + bucket) {}

        // Non-const to const iterator conversion (not needed when already const)
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wclass-conversion"
#endif
        template <bool OtherIsConst = IsConst, std::enable_if_t<!OtherIsConst, int> = 0>
        constexpr operator hashmap_iterator<true, HashMapType>() const noexcept {
            return hashmap_iterator<true, HashMapType>(kv_);
        }
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

        constexpr hashmap_iterator& operator++() noexcept {
            ++kv_;
            return *this;
        }

        constexpr hashmap_iterator operator++(int) noexcept {
            auto copy = *this;
            ++(*this);
            return copy;
        }

        constexpr hashmap_iterator& operator--() noexcept {
            --kv_;
            return *this;
        }

        constexpr hashmap_iterator operator--(int) noexcept {
            auto copy = *this;
            --(*this);
            return copy;
        }

        constexpr hashmap_iterator operator+(difference_type diff) const noexcept {
            auto copy = *this;
            copy.kv_ += diff;
            return copy;
        }

        constexpr reference operator*() const noexcept { return *kv_; }
        constexpr pointer operator->() const noexcept { return kv_; }

        template <bool OtherIsConst>
        constexpr bool operator==(const hashmap_iterator<OtherIsConst, HashMapType>& rhs) const noexcept {
            return kv_ == rhs.kv_;
        }

        template <bool OtherIsConst>
        constexpr bool operator!=(const hashmap_iterator<OtherIsConst, HashMapType>& rhs) const noexcept {
            return !(*this == rhs);
        }

    private:
        pointer kv_;
        template <bool, typename> friend class hashmap_iterator;
        friend HashMapType;
    };

    using iterator = hashmap_iterator<false, htype>;
    using const_iterator = hashmap_iterator<true, htype>;

    // A shared, never-written index for tables that have not allocated one of
    // their own yet: every entry reads as an empty bucket, so a lookup on an
    // empty table takes the usual `next < 0` early-out with no test of its own,
    // and the map stays allocation-free until its first insert. Write paths all
    // go through reserve()/rehash() first, which replaces _index before any
    // entry is written, so the sentinel itself is never written.
    static Index* empty_index() noexcept {
        static Index s_empty_index[4] = {{INACTIVE, 0}, {INACTIVE, 0}, {INACTIVE, 0}, {INACTIVE, 0}};
        return s_empty_index;
    }

    void init(size_type bucket, float mlf = EMH_DEFAULT_LOAD_FACTOR) {
        _pairs = nullptr;
        _index = nullptr;
        _mask = _num_buckets = 0;
        _num_filled = 0;
        _pairs_capacity = 0;
        _mlf = static_cast<uint32_t>((1 << 28) / EMH_DEFAULT_LOAD_FACTOR);
        max_load_factor(mlf);
        if (bucket == 0) {
            _index = empty_index();
            _last = 0;
            _etail = INACTIVE;
#if EMH_HIGH_LOAD
            _ehead = 0;
#endif
            return;
        }
        rehash(bucket);
    }

    explicit HashMap(size_type bucket = 0, float mlf = EMH_DEFAULT_LOAD_FACTOR) { init(bucket, mlf); }

    HashMap(const HashMap& rhs)
        : _eq(rhs._eq), _pair_allocator(PairAllocTraits::select_on_container_copy_construction(rhs._pair_allocator)),
          _index_allocator(IndexAllocTraits::select_on_container_copy_construction(rhs._index_allocator)) {
        init(0);
        copy_from(rhs);
    }

    HashMap(HashMap&& rhs) noexcept(std::is_nothrow_move_constructible<PairAlloc>::value &&
                                    std::is_nothrow_move_constructible<IndexAlloc>::value &&
                                    std::is_nothrow_move_constructible<HashT>::value &&
                                    std::is_nothrow_move_constructible<EqT>::value)
        : _index(rhs._index), _pairs(rhs._pairs), _mask(rhs._mask), _num_buckets(rhs._num_buckets),
          _num_filled(rhs._num_filled), _last(rhs._last),
#if EMH_HIGH_LOAD
          _ehead(rhs._ehead),
#endif
          _etail(rhs._etail), _pairs_capacity(rhs._pairs_capacity), _mlf(rhs._mlf), _hasher(std::move(rhs._hasher)),
          _eq(std::move(rhs._eq)), _pair_allocator(std::move(rhs._pair_allocator)),
          _index_allocator(std::move(rhs._index_allocator)) {
        steal_storage_from(rhs);
    }

    HashMap(std::initializer_list<value_type> ilist) {
        init(static_cast<size_type>(ilist.size()));
        for (auto it = ilist.begin(); it != ilist.end(); ++it)
            (void)do_insert(*it);
    }

    template <class InputIt> HashMap(InputIt first, InputIt last, size_type bucket_count = 4) {
        init(static_cast<size_type>(std::distance(first, last)) + bucket_count);
        for (; first != last; ++first)
            (void)emplace(*first);
    }

    explicit HashMap(const allocator_type& alloc) : _pair_allocator(alloc), _index_allocator(alloc) { init(2); }

    HashMap(size_type bucket, float mlf, const allocator_type& alloc)
        : _pair_allocator(alloc), _index_allocator(alloc) {
        init(bucket, mlf);
    }

    HashMap(const HashMap& rhs, const allocator_type& alloc)
        : _eq(rhs._eq), _pair_allocator(alloc), _index_allocator(alloc) {
        init(0);
        copy_from(rhs);
    }

    HashMap(HashMap&& rhs, const allocator_type& alloc) noexcept(PairAllocTraits::is_always_equal::value &&
                                                                 IndexAllocTraits::is_always_equal::value &&
                                                                 std::is_nothrow_move_constructible<HashT>::value &&
                                                                 std::is_nothrow_move_constructible<EqT>::value)
        : _hasher(std::move(rhs._hasher)), _eq(std::move(rhs._eq)), _pair_allocator(alloc), _index_allocator(alloc) {
        if (_pair_allocator == rhs._pair_allocator && _index_allocator == rhs._index_allocator) {
            _mlf = rhs._mlf;
            steal_storage_from(rhs);
        } else {
            init(0);
            _mlf = rhs._mlf;
            move_elements_from(rhs);
        }
    }

    HashMap& operator=(const HashMap& rhs) {
        if (this != &rhs) {
            // Copy-and-swap gives the strong exception guarantee: if copying an
            // element throws, *this keeps its old contents and nothing leaks.
            if constexpr (PairAllocTraits::propagate_on_container_copy_assignment::value) {
                HashMap tmp(rhs, rhs.get_allocator());
                swap(tmp);
            } else {
                HashMap tmp(rhs, get_allocator());
                swap(tmp);
            }
        }
        return *this;
    }

    HashMap& operator=(HashMap&& rhs) noexcept(
        (PairAllocTraits::propagate_on_container_move_assignment::value ||
         (PairAllocTraits::is_always_equal::value && IndexAllocTraits::is_always_equal::value)) &&
        std::is_nothrow_move_assignable<PairAlloc>::value && std::is_nothrow_move_assignable<IndexAlloc>::value &&
        std::is_nothrow_move_assignable<HashT>::value && std::is_nothrow_move_assignable<EqT>::value) {
        if (this != &rhs) {
            if constexpr (PairAllocTraits::propagate_on_container_move_assignment::value) {
                release_all();
                _pair_allocator = std::move(rhs._pair_allocator);
                _index_allocator = std::move(rhs._index_allocator);
                _hasher = std::move(rhs._hasher);
                _eq = std::move(rhs._eq);
                _mlf = rhs._mlf;
                steal_storage_from(rhs);
            } else if (_pair_allocator == rhs._pair_allocator && _index_allocator == rhs._index_allocator) {
                release_all();
                _hasher = std::move(rhs._hasher);
                _eq = std::move(rhs._eq);
                _mlf = rhs._mlf;
                steal_storage_from(rhs);
            } else {
                // Unequal non-propagating allocators: storage owned by rhs cannot
                // be adopted, so move its elements into storage from our allocators.
                release_all();
                _hasher = std::move(rhs._hasher);
                _eq = std::move(rhs._eq);
                _mlf = rhs._mlf;
                move_elements_from(rhs);
            }
        }
        return *this;
    }

    template <typename Con> bool operator==(const Con& rhs) const {
        if (size() != rhs.size())
            return false;

        for (auto it = begin(), last = end(); it != last; ++it) {
            auto oi = rhs.find(it->first);
            if (oi == rhs.end() || it->second != oi->second)
                return false;
        }
        return true;
    }

    template <typename Con> bool operator!=(const Con& rhs) const { return !(*this == rhs); }

    ~HashMap() noexcept {
        clearkv();
        dealloc_bucket(_pairs, _pairs_capacity);
        dealloc_index(_index, _num_buckets);
        _num_filled = 0;
        _index = nullptr;
        _pairs = nullptr;
    }

    void clone(const HashMap& rhs) {
        _hasher = rhs._hasher;
        // _eq is copied by the copy constructors (copy-construct, so EqT need
        // not be copy-assignable).
        _num_buckets = rhs._num_buckets;
        _num_filled = 0;
        // _pairs_capacity is NOT overwritten - it was set by caller based on allocation size
        _mlf = rhs._mlf;
        _last = rhs._last;
        _mask = rhs._mask;
#if EMH_HIGH_LOAD
        _ehead = rhs._ehead;
#endif
        _etail = rhs._etail;

        auto opairs = rhs._pairs;
        memcpy(reinterpret_cast<char*>(_index), reinterpret_cast<char*>(rhs._index),
               (_num_buckets + EAD) * sizeof(Index));

        if (is_trivially_copyable()) {
            memcpy(reinterpret_cast<char*>(_pairs), reinterpret_cast<char*>(opairs),
                   rhs._num_filled * sizeof(value_type));
            _num_filled = rhs._num_filled;
        } else {
            // Grow _num_filled with each constructed slot so that a throwing
            // copy leaves only successfully constructed elements counted.
            for (size_type slot = 0; slot < rhs._num_filled; slot++) {
                emh_construct_noexcept([&] { new (_pairs + slot) value_type(opairs[slot]); });
                ++_num_filled;
            }
        }
    }

    void swap(HashMap& rhs) noexcept {
        std::swap(_eq, rhs._eq);
        std::swap(_hasher, rhs._hasher);
        std::swap(_pairs, rhs._pairs);
        std::swap(_index, rhs._index);
        std::swap(_num_buckets, rhs._num_buckets);
        std::swap(_num_filled, rhs._num_filled);
        std::swap(_pairs_capacity, rhs._pairs_capacity);
        std::swap(_mask, rhs._mask);
        std::swap(_mlf, rhs._mlf);
        std::swap(_last, rhs._last);
#if EMH_HIGH_LOAD
        std::swap(_ehead, rhs._ehead);
#endif
        std::swap(_etail, rhs._etail);
        std::swap(_pair_allocator, rhs._pair_allocator);
        std::swap(_index_allocator, rhs._index_allocator);
    }

    // ADL-findable swap, so generic code written as "using std::swap; swap(a, b);"
    // resolves to this member-wise exchange instead of the generic std::swap --
    // three move assignments, each of which hands the moved-from map a fresh
    // allocation, where exchanging what two maps already own needs none.
    friend void swap(HashMap& a, HashMap& b) noexcept { a.swap(b); }

    // -------------------------------------------------------------
    iterator first() { return iterator{this, 0}; }
    iterator last() { return iterator{this, _num_filled - 1}; }
    const_iterator first() const { return const_iterator{this, 0}; }
    const_iterator last() const { return const_iterator{this, _num_filled - 1}; }

    // no exception if empty
    value_type& front() {
        assert(_num_filled > 0);
        return _pairs[0];
    }
    const value_type& front() const {
        assert(_num_filled > 0);
        return _pairs[0];
    }
    value_type& back() {
        assert(_num_filled > 0);
        return _pairs[_num_filled - 1];
    }
    const value_type& back() const {
        assert(_num_filled > 0);
        return _pairs[_num_filled - 1];
    }

    void pop_front() {
        assert(_num_filled > 0);
        erase(begin());
    }
    void pop_back() {
        assert(_num_filled > 0);
        erase(last());
    }

    constexpr iterator begin() { return first(); }
    constexpr const_iterator cbegin() const { return first(); }
    constexpr const_iterator begin() const { return first(); }

    constexpr iterator end() { return {this, _num_filled}; }
    constexpr const_iterator cend() const { return {this, _num_filled}; }
    constexpr const_iterator end() const { return cend(); }

    const value_type* values() const noexcept { return _pairs; }
    const Index* index() const noexcept { return _index; }

    [[nodiscard]] size_type size() const noexcept { return _num_filled; }
    [[nodiscard]] bool empty() const noexcept { return _num_filled == 0; }
    [[nodiscard]] size_type bucket_count() const noexcept { return _num_buckets; }
    [[nodiscard]] float load_factor() const noexcept {
        return static_cast<float>(_num_filled) / (static_cast<float>(_mask) + 1.0f);
    }

    [[nodiscard]] const HashT& hash_function() const noexcept { return _hasher; }
    [[nodiscard]] const EqT& key_eq() const noexcept { return _eq; }
    [[nodiscard]] allocator_type get_allocator() const noexcept { return allocator_type(_pair_allocator); }

    void max_load_factor(float mlf) {
        if (mlf <= 0.999f && mlf > EMH_MIN_LOAD_FACTOR) {
            _mlf = static_cast<uint32_t>((1 << 28) / mlf);
            if (_num_buckets != 0) {
                const auto need_size = static_cast<size_type>(static_cast<double>(_num_buckets) * max_load_factor()) +
                                       PAIRS_CAPACITY_BUFFER;
                if (need_size > _pairs_capacity)
                    realloc_pairs(need_size);
            }
        }
    }

    [[nodiscard]] constexpr float max_load_factor() const noexcept {
        return static_cast<float>(1 << 28) / static_cast<float>(_mlf);
    }
    [[nodiscard]] constexpr uint64_t max_size() const noexcept { return 1ull << (sizeof(_num_buckets) * 8 - 1); }
    [[nodiscard]] constexpr uint64_t max_bucket_count() const noexcept { return max_size(); }

#if EMH_STATIS
    // Returns the bucket number where the element with key k is located.
    size_type bucket(const KeyT& key) const {
        const auto bucket = hash_bucket(key);
        const auto next_bucket = _index[bucket].next;
        if (static_cast<int>(next_bucket) < 0)
            return 0;
        else if (bucket == next_bucket)
            return bucket + 1;

        return hash_main(bucket) + 1;
    }

    // Returns the number of collision elements in pos bucket.
    size_type bucket_size(const size_type bucket) const {
        auto next_bucket = _index[bucket].next;
        if (static_cast<int>(next_bucket) < 0)
            return 0;

        next_bucket = hash_main(bucket);
        size_type ibucket_size = 1;

        while (true) {
            const auto nbucket = _index[next_bucket].next;
            if (nbucket == next_bucket) {
                break;
            }
            ibucket_size++;
            next_bucket = nbucket;
        }
        return ibucket_size;
    }

    size_type get_main_bucket(const size_type bucket) const {
        auto next_bucket = _index[bucket].next;
        if (static_cast<int>(next_bucket) < 0)
            return INACTIVE;

        return hash_main(bucket);
    }

    size_type get_diss(size_type bucket, size_type next_bucket, const size_type slots) const {
        auto pbucket = reinterpret_cast<uintptr_t>(&_pairs[bucket]);
        auto pnext = reinterpret_cast<uintptr_t>(&_pairs[next_bucket]);
        if (pbucket / EMH_CACHE_LINE_SIZE == pnext / EMH_CACHE_LINE_SIZE)
            return 0;
        size_type diff = pbucket > pnext ? (pbucket - pnext) : (pnext - pbucket);
        if (diff / EMH_CACHE_LINE_SIZE < slots - 1)
            return diff / EMH_CACHE_LINE_SIZE + 1;
        return slots - 1;
    }

    int get_bucket_info(const size_type bucket, size_type steps[], const size_type slots) const {
        auto next_bucket = _index[bucket].next;
        if (static_cast<int>(next_bucket) < 0)
            return -1;

        const auto main_bucket = hash_main(bucket);
        if (next_bucket == main_bucket)
            return 1;
        else if (main_bucket != bucket)
            return 0;

        steps[get_diss(bucket, next_bucket, slots)]++;
        size_type ibucket_size = 2;
        // find a empty and linked it to tail
        while (true) {
            const auto nbucket = _index[next_bucket].next;
            if (nbucket == next_bucket)
                break;

            steps[get_diss(nbucket, next_bucket, slots)]++;
            ibucket_size++;
            next_bucket = nbucket;
        }
        return static_cast<int>(ibucket_size);
    }

    void dump_statics() const {
        const size_type slots = 128;
        size_type buckets[slots + 1] = {0};
        size_type steps[slots + 1] = {0};
        for (size_type bucket = 0; bucket < _num_buckets; ++bucket) {
            auto bsize = get_bucket_info(bucket, steps, slots);
            if (bsize > 0)
                buckets[bsize]++;
        }

        size_type sumb = 0, collision = 0, sumc = 0, finds = 0, sumn = 0;
        puts("============== buckets size ration =========");
        for (size_type i = 0; i < sizeof(buckets) / sizeof(buckets[0]); i++) {
            const auto bucketsi = buckets[i];
            if (bucketsi == 0)
                continue;
            sumb += bucketsi;
            sumn += bucketsi * i;
            collision += bucketsi * (i - 1);
            finds += bucketsi * i * (i + 1) / 2;
            printf("  %2u  %8u  %2.2lf|  %.2lf\n", i, bucketsi, bucketsi * 100.0 * i / _num_filled,
                   sumn * 100.0 / _num_filled);
        }

        puts("========== collision miss ration ===========");
        for (size_type i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
            sumc += steps[i];
            if (steps[i] <= 2)
                continue;
            printf("  %2u  %8u  %.2lf  %.2lf\n", i, steps[i], steps[i] * 100.0 / collision, sumc * 100.0 / collision);
        }

        if (sumb == 0)
            return;
        printf(
            "    _num_filled/bucket_size/packed collision/cache_miss/hit_find = %u/%.2lf/%zd/ %.2lf%%/%.2lf%%/%.2lf\n",
            _num_filled, _num_filled * 1.0 / sumb, sizeof(value_type), (collision * 100.0 / _num_filled),
            (collision - steps[0]) * 100.0 / _num_filled, finds * 1.0 / _num_filled);
        assert(sumn == _num_filled);
        assert(sumc == collision);
        puts("============== buckets size end =============");
    }
#endif

    // only useful for at function if not find key then return zero
    void pack_zero(ValueT zero) { _pairs[_num_filled] = {KeyT(), zero}; }

    // ------------------------------------------------------------
    template <typename K = KeyT> iterator find(const K& key) noexcept { return {this, find_filled_slot(key)}; }

    template <typename K = KeyT> const_iterator find(const K& key) const noexcept {
        return {this, find_filled_slot(key)};
    }

    /// @brief Hash a key exactly as the map does.
    ///
    /// Feed the result to the `key_hash` overloads below: a caller that looks a
    /// key up several times, or that already holds the hash, computes it once.
    template <typename K = KeyT> [[nodiscard]] uint64_t hash(const K& key) const noexcept { return hash_key(key); }

    // if key is not found, crash
    template <typename K = KeyT> ValueT& at(const K& key) {
        const auto slot = find_filled_slot(key);
        if (slot == _num_filled)
            EMH_CRASH();
        return _pairs[slot].second;
    }

    template <typename K = KeyT> const ValueT& at(const K& key) const {
        const auto slot = find_filled_slot(key);
        if (slot == _num_filled)
            EMH_CRASH();
        return _pairs[slot].second;
    }

    /// @name Lookups taking a precomputed hash
    ///
    /// @param key_hash MUST be the value `hash(key)` returned on this map (the
    /// same hash pipeline). A stale, foreign, or key-mismatched value silently
    /// breaks lookups -- it is a performance interface, not a safety one.
    ///@{
#ifndef EMH_NO_NONSTD_API
    template <typename K = KeyT> iterator find(const K& key, uint64_t key_hash) noexcept {
        return {this, find_filled_slot(key, key_hash)};
    }

    template <typename K = KeyT> const_iterator find(const K& key, uint64_t key_hash) const noexcept {
        return {this, find_filled_slot(key, key_hash)};
    }
#endif

    /// Portable precomputed-hash lookup. `key_hash` must come from hash(key).
    template <typename K = KeyT> iterator find_with_hash(const K& key, uint64_t key_hash) noexcept {
        return {this, find_filled_slot(key, key_hash)};
    }

    template <typename K = KeyT> const_iterator find_with_hash(const K& key, uint64_t key_hash) const noexcept {
        return {this, find_filled_slot(key, key_hash)};
    }

#ifndef EMH_NO_NONSTD_API
    // if key is not found, crash
    template <typename K = KeyT> ValueT& at(const K& key, uint64_t key_hash) {
        const auto slot = find_filled_slot(key, key_hash);
        if (slot == _num_filled)
            EMH_CRASH();
        return _pairs[slot].second;
    }

    template <typename K = KeyT> const ValueT& at(const K& key, uint64_t key_hash) const {
        const auto slot = find_filled_slot(key, key_hash);
        if (slot == _num_filled)
            EMH_CRASH();
        return _pairs[slot].second;
    }

    template <typename K = KeyT> [[nodiscard]] bool contains(const K& key, uint64_t key_hash) const noexcept {
        return find_filled_slot(key, key_hash) != _num_filled;
    }

    template <typename K = KeyT> size_type count(const K& key, uint64_t key_hash) const noexcept {
        return find_filled_slot(key, key_hash) == _num_filled ? 0 : 1;
    }

    [[nodiscard]] bool try_get(const KeyT& key, ValueT& val, uint64_t key_hash) const noexcept {
        const auto slot = find_filled_slot(key, key_hash);
        const auto found = slot != _num_filled;
        if (found) {
            val = _pairs[slot].second;
        }
        return found;
    }
#endif
    ///@}
    // Note: the pointer-returning try_get(key, key_hash) overload was removed:
    // for integral value types it made try_get(key, val) an ambiguous call
    // (the value lvalue could convert to uint64_t), producing compile errors
    // in multi-header builds and silently wrong overload selection elsewhere.
    // Use try_get(key, val, hash(key)) or the pointer form try_get(key).

    const ValueT& index(const uint32_t slot) const noexcept { return _pairs[slot].second; }

    ValueT& index(const uint32_t slot) noexcept { return _pairs[slot].second; }

    /// @brief Check if a key exists in the map.
    /// @param key The key to search for.
    /// @return true if the key exists, false otherwise.
    /// @note Faster than count() > 0 for existence checks.
    template <typename K = KeyT> [[nodiscard]] bool contains(const K& key) const noexcept {
        return find_filled_slot(key) != _num_filled;
    }

    template <typename K = KeyT> size_type count(const K& key) const noexcept {
        return find_filled_slot(key) == _num_filled ? 0 : 1;
    }

    // `found.second` does not exist on this iterator: compare with end()/cend().
    // The const overload is what makes equal_range callable on a const map.
    template <typename K = KeyT> std::pair<iterator, iterator> equal_range(const K& key) {
        const auto found = find(key);
        if (found == end())
            return {found, found};
        else
            return {found, std::next(found)};
    }

    template <typename K = KeyT> std::pair<const_iterator, const_iterator> equal_range(const K& key) const {
        const auto found = find(key);
        if (found == cend())
            return {found, found};
        else
            return {found, std::next(found)};
    }

    void merge(HashMap& rhs) {
        if (empty()) {
            *this = std::move(rhs);
            return;
        }

        for (auto rit = rhs.begin(); rit != rhs.end();) {
            auto fit = find(rit->first);
            if (fit == end()) {
                (void)insert_unique_impl(rit->first, std::move(rit->second));
                rit = rhs.erase(rit);
            } else {
                ++rit;
            }
        }
    }

private:
    // SFINAE gate for heterogeneous overloads: enabled only when BOTH the hasher
    // and the equality are transparent (the C++20 unordered-container
    // convention), and only for key forms they actually accept.
    template <typename K>
    using hetero_enable = std::enable_if_t<has_is_transparent<HashT>::value && has_is_transparent<EqT>::value &&
                                               std::is_invocable_v<const HashT&, const K&> &&
                                               std::is_invocable_v<const EqT&, const K&, const KeyT&>,
                                           int>;

public:
#ifndef EMH_NO_NONSTD_API
    /// Returns the matching ValueT or nullptr if k isn't found.
    /// Heterogeneous form: enabled when the hasher and equality are transparent
    /// (e.g. emhash8::string_hash + std::equal_to<>); looks up a std::string
    /// map with std::string_view / const char* without constructing a temporary.
    template <typename K, hetero_enable<K> = 0> [[nodiscard]] bool try_get(const K& key, ValueT& val) const noexcept {
        const auto slot = find_filled_slot(key);
        const auto found = slot != _num_filled;
        if (found) {
            val = _pairs[slot].second;
        }
        return found;
    }

    template <typename K, hetero_enable<K> = 0> [[nodiscard]] ValueT* try_get(const K& key) noexcept {
        const auto slot = find_filled_slot(key);
        return slot != _num_filled ? &_pairs[slot].second : nullptr;
    }

    template <typename K, hetero_enable<K> = 0> [[nodiscard]] const ValueT* try_get(const K& key) const noexcept {
        const auto slot = find_filled_slot(key);
        return slot != _num_filled ? &_pairs[slot].second : nullptr;
    }

    /// Returns the matching ValueT or nullptr if k isn't found.
    [[nodiscard]] bool try_get(const KeyT& key, ValueT& val) const noexcept {
        const auto slot = find_filled_slot(key);
        const auto found = slot != _num_filled;
        if (found) {
            val = _pairs[slot].second;
        }
        return found;
    }

    /// @brief Get a pointer to the value for a key, or nullptr if not found.
    /// @param key The key to look up.
    /// @return Pointer to the value if found, nullptr otherwise.
    /// @note More efficient than find() + iterator dereference.
    /// @code
    ///   if (auto* pval = map.try_get(key)) { use(*pval); }
    /// @endcode
    [[nodiscard]] ValueT* try_get(const KeyT& key) noexcept {
        const auto slot = find_filled_slot(key);
        return slot != _num_filled ? &_pairs[slot].second : nullptr;
    }

    /// @brief Const version of try_get().
    [[nodiscard]] const ValueT* try_get(const KeyT& key) const noexcept {
        const auto slot = find_filled_slot(key);
        return slot != _num_filled ? &_pairs[slot].second : nullptr;
    }

    /// @brief Set value if key exists, do nothing if it doesn't.
    /// @param key The key to look up.
    /// @param val The new value to set.
    /// @return true if the key existed and value was updated, false if key not found.
    /// @note Only available in emhash5/8.
    [[nodiscard]] bool try_set(const KeyT& key, const ValueT& val) noexcept {
        const auto slot = find_filled_slot(key);
        if (slot == _num_filled)
            return false;

        _pairs[slot].second = val;
        return true;
    }

    /// set value if key exist
    [[nodiscard]] bool try_set(const KeyT& key, ValueT&& val) noexcept {
        const auto slot = find_filled_slot(key);
        if (slot == _num_filled)
            return false;

        _pairs[slot].second = std::move(val);
        return true;
    }
#endif

    // -----------------------------------------------------
    std::pair<iterator, bool> do_insert(const value_type& value) {
        const auto key_hash = hash_key(value.first);
        const auto bucket = find_or_allocate(value.first, key_hash);
        const auto bempty = emh_empty(bucket);
        if (bempty) {
            EMH_NEW(value.first, value.second, bucket, key_hash);
        }

        const auto slot = _index[bucket].slot & _mask;
        return {{this, slot}, bempty};
    }

    std::pair<iterator, bool> do_insert(value_type&& value) {
        const auto key_hash = hash_key(value.first);
        const auto bucket = find_or_allocate(value.first, key_hash);
        const auto bempty = emh_empty(bucket);
        if (bempty) {
            EMH_NEW(std::move(value.first), std::move(value.second), bucket, key_hash);
        }

        const auto slot = _index[bucket].slot & _mask;
        return {{this, slot}, bempty};
    }

    template <typename K, typename V> EMH_INLINE std::pair<iterator, bool> do_insert(K&& key, V&& val) {
        const auto key_hash = hash_key(key);
        const auto bucket = find_or_allocate(key, key_hash);
        const auto bempty = emh_empty(bucket);
        if (bempty) {
            EMH_NEW(std::forward<K>(key), std::forward<V>(val), bucket, key_hash);
        }

        const auto slot = _index[bucket].slot & _mask;
        return {{this, slot}, bempty};
    }

    /// try_emplace core: constructs the mapped value in place from args.
    /// Unlike do_insert(K&&, V&&) it accepts zero or multiple mapped-value
    /// constructor arguments (issue #104). If the key already exists, no value
    /// is constructed and the arguments are left untouched, as required by std.
    template <typename K, class... Args> std::pair<iterator, bool> do_try_emplace(K&& key, Args&&... args) {
        const auto key_hash = hash_key(key);
        const auto bucket = find_or_allocate(key, key_hash);
        const auto bempty = emh_empty(bucket);
        if (bempty) {
            EMH_NEW(std::forward<K>(key), ValueT(std::forward<Args>(args)...), bucket, key_hash);
        }

        const auto slot = _index[bucket].slot & _mask;
        return {{this, slot}, bempty};
    }

    template <typename K, typename V> std::pair<iterator, bool> do_assign(K&& key, V&& val) {
        check_expand_need();
        const auto key_hash = hash_key(key);
        const auto bucket = find_or_allocate(key, key_hash);
        const auto bempty = emh_empty(bucket);
        if (bempty) {
            EMH_NEW(std::forward<K>(key), std::forward<V>(val), bucket, key_hash);
        } else {
            _pairs[_index[bucket].slot & _mask].second = std::move(val);
        }

        const auto slot = _index[bucket].slot & _mask;
        return {{this, slot}, bempty};
    }

    std::pair<iterator, bool> insert(const value_type& p) {
        check_expand_need();
        return do_insert(p);
    }

    std::pair<iterator, bool> insert(value_type&& p) {
        check_expand_need();
        return do_insert(std::move(p));
    }

    template <typename P, typename = std::enable_if_t<std::is_constructible<value_type, P&&>::value &&
                                                      !std::is_same<std::decay_t<P>, value_type>::value>>
    std::pair<iterator, bool> insert(P&& p) {
        check_expand_need();
        return do_insert(value_type(std::forward<P>(p)));
    }

    iterator insert(const_iterator hint, const value_type& p) {
        (void)hint;
        return insert(p).first;
    }

    iterator insert(const_iterator hint, value_type&& p) {
        (void)hint;
        return insert(std::move(p)).first;
    }

    template <typename P, typename = std::enable_if_t<std::is_constructible<value_type, P&&>::value>>
    iterator insert(const_iterator hint, P&& p) {
        (void)hint;
        return insert(std::forward<P>(p)).first;
    }

    template <typename Iter> void insert(Iter first, Iter last) {
        reserve(static_cast<uint64_t>(std::distance(first, last)) + static_cast<uint64_t>(_num_filled), false);
        for (; first != last; ++first)
            do_insert(first->first, first->second);
    }

    void insert(std::initializer_list<value_type> ilist) {
        reserve(ilist.size() + _num_filled, false);
        for (auto it = ilist.begin(); it != ilist.end(); ++it)
            (void)do_insert(*it);
    }

    /// @brief Insert a key-value pair without checking for duplicates.
    /// @param key The key to insert.
    /// @param val The value to insert.
    /// @return The bucket index where the element was inserted.
    /// @pre The key must NOT already exist in the map. Use contains() to verify
    ///      if unsure. Violating this precondition creates a duplicate entry and
    ///      corrupts the map's invariants (size, find, erase all break).
    /// @note 20-40% faster than insert() when uniqueness is guaranteed by the caller.
    /// @warning Inserting a duplicate key causes undefined behavior — no runtime check.
private:
    template <typename K, typename V> size_type insert_unique_impl(K&& key, V&& val) {
        check_expand_need();
        const auto key_hash = hash_key(key);
        auto bucket = find_unique_bucket(key_hash);
        EMH_NEW(std::forward<K>(key), std::forward<V>(val), bucket, key_hash);
        return bucket;
    }

    size_type insert_unique_impl(value_type&& value) {
        return insert_unique_impl(std::move(value.first), std::move(value.second));
    }

    size_type insert_unique_impl(const value_type& value) { return insert_unique_impl(value.first, value.second); }

public:
#ifndef EMH_NO_NONSTD_API
    template <typename K, typename V> size_type insert_unique(K&& key, V&& val) {
        return insert_unique_impl(std::forward<K>(key), std::forward<V>(val));
    }

    size_type insert_unique(value_type&& value) { return insert_unique_impl(std::move(value)); }

    size_type insert_unique(const value_type& value) { return insert_unique_impl(value); }
#endif

    template <class... Args> EMH_INLINE std::pair<iterator, bool> emplace(Args&&... args) {
        if constexpr (sizeof...(Args) == 2) {
            check_expand_need();
            return do_insert(std::forward<Args>(args)...);
        } else if constexpr (sizeof...(Args) == 1) {
            return insert(std::forward<Args>(args)...);
        } else {
            check_expand_need();
            return do_insert(value_type(std::forward<Args>(args)...));
        }
    }

    // no any optimize for position
    template <class... Args> iterator emplace_hint(const_iterator hint, Args&&... args) {
        (void)hint;
        return emplace(std::forward<Args>(args)...).first;
    }

    template <class... Args> std::pair<iterator, bool> try_emplace(const KeyT& k, Args&&... args) {
        check_expand_need();
        if constexpr (sizeof...(Args) == 1)
            return do_insert(k, std::forward<Args>(args)...);
        else
            return do_try_emplace(k, std::forward<Args>(args)...);
    }

    template <class... Args> std::pair<iterator, bool> try_emplace(KeyT&& k, Args&&... args) {
        check_expand_need();
        if constexpr (sizeof...(Args) == 1)
            return do_insert(std::move(k), std::forward<Args>(args)...);
        else
            return do_try_emplace(std::move(k), std::forward<Args>(args)...);
    }

#ifndef EMH_NO_NONSTD_API
    template <class... Args> size_type emplace_unique(Args&&... args) {
        return insert_unique_impl(std::forward<Args>(args)...);
    }
#endif

    std::pair<iterator, bool> insert_or_assign(const KeyT& key, ValueT&& val) {
        return do_assign(key, std::forward<ValueT>(val));
    }

    std::pair<iterator, bool> insert_or_assign(KeyT&& key, ValueT&& val) {
        return do_assign(std::move(key), std::forward<ValueT>(val));
    }

#ifndef EMH_NO_NONSTD_API
    /// Return the old value or ValueT() if it didn't exist.
    [[nodiscard]] ValueT set_get(const KeyT& key, const ValueT& val) {
        check_expand_need();
        const auto key_hash = hash_key(key);
        const auto bucket = find_or_allocate(key, key_hash);
        if (emh_empty(bucket)) {
            EMH_NEW(key, val, bucket, key_hash);
            return ValueT();
        } else {
            const auto slot = _index[bucket].slot & _mask;
            ValueT old_value(val);
            std::swap(_pairs[slot].second, old_value);
            return old_value;
        }
    }
#endif

    /// Like std::map<KeyT, ValueT>::operator[].
    EMH_INLINE ValueT& operator[](const KeyT& key) {
        check_expand_need();
        const auto key_hash = hash_key(key);
        const auto bucket = find_or_allocate(key, key_hash);
        if (emh_empty(bucket)) {
            /* Check if inserting a value rather than overwriting an old entry */
            EMH_NEW(key, std::move(ValueT()), bucket, key_hash);
        }

        const auto slot = _index[bucket].slot & _mask;
        return _pairs[slot].second;
    }

    ValueT& operator[](KeyT&& key) {
        check_expand_need();
        const auto key_hash = hash_key(key);
        const auto bucket = find_or_allocate(key, key_hash);
        if (emh_empty(bucket)) {
            EMH_NEW(std::move(key), std::move(ValueT()), bucket, key_hash);
        }

        const auto slot = _index[bucket].slot & _mask;
        return _pairs[slot].second;
    }

    /// @brief Erase an element by key.
    /// @param key The key of the element to erase.
    /// @return 1 if the element was erased, 0 if the key was not found.
    /// Erase an element from the hash table.
    /// return 0 if element was not found
    EMH_INLINE size_type erase(const KeyT& key) {
        const auto key_hash = hash_key(key);
        const auto sbucket = find_filled_bucket(key, key_hash);
        if (sbucket == INACTIVE)
            return 0;

        const auto main_bucket = key_hash & _mask;
        erase_slot(sbucket, static_cast<size_type>(main_bucket));
        return 1;
    }

    /// @brief Erase by key with a hash precomputed by hash(); see the lookup
    ///        overloads above for the contract on @p key_hash.
    size_type erase(const KeyT& key, uint64_t key_hash) {
        const auto sbucket = find_filled_bucket(key, key_hash);
        if (sbucket == INACTIVE)
            return 0;

        erase_slot(sbucket, static_cast<size_type>(key_hash & _mask));
        return 1;
    }

    /// @brief Heterogeneous erase: looks up @p key of any form the transparent
    ///        hasher and equality accept (e.g. std::string_view or const char*
    ///        for std::string keys) without constructing a temporary KeyT.
    ///        Requires HashT and EqT to be transparent (is_transparent), e.g.
    ///        emhash8::string_hash + std::equal_to<>.
    template <typename K, hetero_enable<K> = 0> size_type erase(const K& key) {
        const auto key_hash = hash_key(key);
        const auto sbucket = find_filled_bucket(key, key_hash);
        if (sbucket == INACTIVE)
            return 0;

        erase_slot(sbucket, static_cast<size_type>(key_hash & _mask));
        return 1;
    }

    /// @brief Heterogeneous erase with a hash precomputed by hash(key) of the
    ///        SAME key form; see the overload above for the requirements.
    template <typename K, hetero_enable<K> = 0> size_type erase(const K& key, uint64_t key_hash) {
        const auto sbucket = find_filled_bucket(key, key_hash);
        if (sbucket == INACTIVE)
            return 0;

        erase_slot(sbucket, static_cast<size_type>(key_hash & _mask));
        return 1;
    }

    // iterator erase(const_iterator begin_it, const_iterator end_it)
    EMH_INLINE iterator erase(const const_iterator& cit) {
        const auto slot = static_cast<size_type>(cit.kv_ - _pairs);
        size_type main_bucket;
        const auto sbucket = find_slot_bucket(slot, main_bucket);
        erase_slot(sbucket, main_bucket);
        return {this, slot};
    }

    // void-returning erase (skips the iterator return); same work as erase(const_iterator)
    void _erase(const const_iterator& cit) noexcept {
        const auto slot = static_cast<size_type>(cit.kv_ - _pairs);
        size_type main_bucket;
        const auto sbucket = find_slot_bucket(slot, main_bucket);
        erase_slot(sbucket, main_bucket);
    }

    // only last >= first
    iterator erase(const_iterator first, const_iterator last) {
        const auto first_slot = static_cast<size_type>(first.kv_ - _pairs);
        auto esize = static_cast<long>(last.kv_ - first.kv_);
        auto tsize = static_cast<long>((_pairs + _num_filled) - last.kv_); // last to tail size
        auto next = first;
        while (tsize-- > 0) {
            if (esize-- <= 0)
                break;
            next = ++erase(next);
        }

        // fast erase from last
        if (esize > 0)
            next = this->last();
        while (esize-- > 0)
            next = --erase(next);

        // The element that followed the erased range now lives at first_slot
        // (or the range reached the tail, making it end()).
        return {this, (std::min)(first_slot, static_cast<size_type>(_num_filled))};
    }

    template <typename Pred> size_type erase_if(Pred pred) {
        auto old_size = size();
        for (auto it = begin(); it != end();) {
            if (pred(*it))
                it = erase(it);
            else
                ++it;
        }
        return old_size - size();
    }

    static constexpr bool need_explicit_dtor() {
#if __cplusplus >= 201402L || _MSC_VER > 1600
        return !(std::is_trivially_destructible<KeyT>::value && std::is_trivially_destructible<ValueT>::value);
#else
        return !(std::is_trivially_destructible<KeyT>::value && std::is_trivially_destructible<ValueT>::value);
#endif
    }

    static constexpr bool is_trivially_copyable() {
#if __cplusplus >= 201103L || _MSC_VER > 1600
        return (std::is_trivially_copyable<KeyT>::value && std::is_trivially_copyable<ValueT>::value);
#else
        return (std::is_trivially_copyable<KeyT>::value && std::is_trivially_copyable<ValueT>::value);
#endif
    }

    // Cheap-key test: key equality is a byte compare, so evaluating _eq
    // unconditionally (to fold the EMH_EQHASH tag check into one branch)
    // costs nothing. For expensive keys (e.g. std::string) the tag check must
    // stay a short-circuit guard that skips _eq on mismatch.
    static constexpr bool is_trivial_eq_key() {
        return std::is_integral<KeyT>::value || std::is_pointer<KeyT>::value || std::is_floating_point<KeyT>::value ||
               (std::is_trivially_copyable<KeyT>::value && sizeof(KeyT) <= 16);
    }

    void clearkv() {
        if (need_explicit_dtor()) {
            while (_num_filled--)
                _pairs[_num_filled].~value_type();
        }
    }

    /// Remove all elements, keeping full capacity.
    void clear() noexcept {
        const auto old_filled = _num_filled;
        clearkv();

        if (old_filled > 0)
            memset(reinterpret_cast<char*>(_index), static_cast<int>(INACTIVE), sizeof(_index[0]) * _num_buckets);

        _last = _num_filled = 0;
        _etail = INACTIVE;

#if EMH_HIGH_LOAD
        _ehead = 0;
#endif
    }

    void shrink_to_fit(const float min_factor = EMH_DEFAULT_LOAD_FACTOR / 4) {
        if (load_factor() < min_factor && bucket_count() > 10) // safe guard
            // Size for the element count *at the configured load factor*: sizing
            // for the count alone leaves load_factor() above max_load_factor(),
            // so the next insertion would grow the table again immediately.
            rehash((static_cast<uint64_t>(_num_filled) * _mlf >> 28) + RESERVE_SLOTS);
    }

#if EMH_HIGH_LOAD
#ifdef EMH_PREVET
#undef EMH_PREVET
#endif
#define EMH_PREVET(i, n) i[n].slot
    void set_empty() {
        auto prev = 0;
        for (size_type bucket = 1; bucket < _num_buckets; ++bucket) {
            if (emh_empty(bucket)) {
                if (prev != 0) {
                    EMH_PREVET(_index, bucket) = prev;
                    _index[prev].next = -bucket;
                } else
                    _ehead = bucket;
                prev = bucket;
            }
        }

        if (prev == 0) {
            _ehead = 0;
            return;
        } // no empty bucket
        EMH_PREVET(_index, _ehead) = prev;
        _index[prev].next = 0 - _ehead;
        _ehead = 0 - _index[_ehead].next;
    }

    void clear_empty() {
        auto prev = EMH_PREVET(_index, _ehead);
        while (prev != _ehead) {
            _index[prev].next = INACTIVE;
            prev = EMH_PREVET(_index, prev);
        }
        _index[_ehead].next = INACTIVE;
        _ehead = 0;
    }

    // prev-ehead->next
    size_type pop_empty(const size_type bucket) {
        const auto prev_bucket = EMH_PREVET(_index, bucket);
        const int next_bucket = 0 - _index[bucket].next;

        EMH_PREVET(_index, next_bucket) = prev_bucket;
        _index[prev_bucket].next = -next_bucket;

        _ehead = next_bucket;
        return bucket;
    }

    // ehead->bucket->next
    void push_empty(const int32_t bucket) {
        const int next_bucket = 0 - _index[_ehead].next;
        assert(next_bucket > 0);

        EMH_PREVET(_index, bucket) = _ehead;
        _index[bucket].next = -next_bucket;

        EMH_PREVET(_index, next_bucket) = bucket;
        _index[_ehead].next = -bucket;
        //        _ehead = bucket;
    }
#endif

    /// Make room for this many elements.
    /// @param num_elems  number of elements that must be accommodated
    /// @param force      if true, always rehash to exactly the needed size even if
    ///                   the current capacity is already sufficient (used by the
    ///                   `reserve(required_buckets)` overload to rebuild the index)
    bool reserve(uint64_t num_elems, bool force) {
#if EMH_HIGH_LOAD == 0
        const auto required_buckets = num_elems * _mlf >> 28;
        if (EMH_LIKELY(required_buckets < _num_buckets && !force))
            return false;
#else
        const auto required_buckets = num_elems + num_elems * 1 / 9;
        if (EMH_LIKELY(required_buckets < _mask && !force))
            return false;

        else if (!force && _num_buckets < 16 && _num_filled < _num_buckets)
            return false;

        else if (!force && _num_buckets > EMH_HIGH_LOAD) {
            if (_ehead == 0) {
                set_empty();
                return false;
            } else if (/*_num_filled + 100 < _num_buckets && */ _index[_ehead].next != 0 - _ehead) {
                return false;
            }
        }
#endif
#if EMH_STATIS
        if (_num_filled > EMH_STATIS)
            dump_statics();
#endif

        rehash(required_buckets + RESERVE_SLOTS);
        return true;
    }

    value_type* alloc_bucket(size_type num_buckets) noexcept {
        return PairAllocTraits::allocate(_pair_allocator, num_buckets);
    }

    void dealloc_bucket(value_type* ptr, size_type num_buckets) noexcept {
        if (ptr)
            PairAllocTraits::deallocate(_pair_allocator, ptr, num_buckets);
    }

    Index* alloc_index(size_type num_buckets) noexcept {
        return IndexAllocTraits::allocate(_index_allocator, num_buckets + EAD);
    }

    void dealloc_index(Index* ptr, size_type num_buckets) noexcept {
        if (ptr && ptr != empty_index())
            IndexAllocTraits::deallocate(_index_allocator, ptr, num_buckets + EAD);
    }

    /// Rebuild the index in-place for exactly @p required_buckets.
    /// If the number of filled slots matches @p required_buckets the existing
    /// index is reset and all elements are rehashed; otherwise we rehash to the
    /// requested size.
    bool reserve(size_type required_buckets) noexcept {
        if (_num_filled != required_buckets)
            return reserve(static_cast<uint64_t>(required_buckets), true);

        _last = 0;
#if EMH_HIGH_LOAD
        _ehead = 0;
#endif

        if (_num_buckets != 0)
            memset(reinterpret_cast<char*>(_index), static_cast<int>(INACTIVE), sizeof(_index[0]) * _num_buckets);
        for (size_type slot = 0; slot < _num_filled; ++slot) {
            const auto& key = _pairs[slot].first;
            const auto key_hash = hash_key(key);
            const auto bucket = find_unique_bucket(key_hash);
            _index[bucket] = {bucket, slot | (static_cast<size_type>(key_hash) & ~_mask)};
        }
        return true;
    }

    // Grow the dense pair buffer without touching the index: slot numbers are
    // unchanged, so only the storage pointer/capacity move. Used when
    // max_load_factor() is raised after the table was already allocated.
    void realloc_pairs(size_type need_size) {
        auto new_pairs = alloc_bucket(need_size);
        if (is_trivially_copyable()) {
            if (_pairs)
                memcpy(reinterpret_cast<char*>(new_pairs), reinterpret_cast<char*>(_pairs),
                       _num_filled * sizeof(value_type));
        } else {
            for (size_type slot = 0; slot < _num_filled; slot++) {
                emh_construct_noexcept([&] { new (new_pairs + slot) value_type(std::move(_pairs[slot])); });
                if (need_explicit_dtor())
                    _pairs[slot].~value_type();
            }
        }
        dealloc_bucket(_pairs, _pairs_capacity);
        _pairs = new_pairs;
        _pairs_capacity = need_size;
    }

    void rebuild(size_type num_buckets, size_type required_buckets, size_type old_num_buckets) {
        const auto need_size =
            std::max(static_cast<size_type>(static_cast<double>(num_buckets) * static_cast<double>(max_load_factor())) +
                         PAIRS_CAPACITY_BUFFER,
                     required_buckets + RESERVE_SLOTS);
        auto new_pairs = alloc_bucket(need_size);
        if (is_trivially_copyable()) {
            if (_pairs)
                memcpy(reinterpret_cast<char*>(new_pairs), reinterpret_cast<char*>(_pairs),
                       _num_filled * sizeof(value_type));
        } else {
            for (size_type slot = 0; slot < _num_filled; slot++) {
                emh_construct_noexcept([&] { new (new_pairs + slot) value_type(std::move(_pairs[slot])); });
                if (need_explicit_dtor())
                    _pairs[slot].~value_type();
            }
        }
        dealloc_bucket(_pairs, _pairs_capacity);
        _pairs = new_pairs;
        _pairs_capacity = need_size;

        auto new_index = alloc_index(num_buckets);
        dealloc_index(_index, old_num_buckets);
        _index = new_index;

        memset(reinterpret_cast<char*>(_index), static_cast<int>(INACTIVE), sizeof(_index[0]) * num_buckets);
        memset(reinterpret_cast<char*>(_index + num_buckets), 0, sizeof(_index[0]) * EAD);
    }

    void rehash(uint64_t required_buckets) {
        if (required_buckets < _num_filled)
            return;

        uint64_t buckets = _num_filled > (1u << 16) ? (1u << 16) : 4u;
        while (buckets < required_buckets) {
            buckets *= 2;
        }
        if (buckets >= static_cast<uint64_t>(max_size()) || buckets < _num_filled)
            return;

#if EMH_SAVE_MEM
        if (sizeof(KeyT) < sizeof(size_type) && buckets >= (1ul << (2 * 8)))
            buckets = 2ul << (sizeof(KeyT) * 8);
#endif

        auto num_buckets = static_cast<size_type>(buckets);

#if EMH_REHASH_LOG
        auto last = _last;
        size_type collision = 0;
#endif

#if EMH_HIGH_LOAD
        _ehead = 0;
#endif
        _last = 0;

        _mask = num_buckets - 1;
#if EMH_PACK_TAIL > 1
        _last = _mask;
        num_buckets += num_buckets * EMH_PACK_TAIL / 100; // add more 5-10%
#endif
        auto old_num_buckets = _num_buckets;
        _num_buckets = num_buckets;

        rebuild(num_buckets, static_cast<size_type>(required_buckets), old_num_buckets);

#ifdef EMH_SORT
        std::sort(_pairs, _pairs + _num_filled, [this](const value_type& l, const value_type& r) {
            const auto hashl = hash_key(l.first), hashr = hash_key(r.first);
            auto diff = static_cast<int64_t>((hashl & _mask) - (hashr & _mask));
            if (diff != 0)
                return diff < 0;
            return hashl < hashr;
        });
#endif

        _etail = INACTIVE;
        for (size_type slot = 0; slot < _num_filled; ++slot) {
            const auto& key = _pairs[slot].first;
            const auto key_hash = hash_key(key);
            const auto bucket = find_unique_bucket(key_hash);
            _index[bucket] = {bucket, slot | (static_cast<size_type>(key_hash) & ~_mask)};

#if EMH_REHASH_LOG
            if (bucket != hash_main(bucket))
                collision++;
#endif
        }

#if EMH_REHASH_LOG
        if (_num_filled > EMH_REHASH_LOG) {
            auto mbucket = _num_filled - collision;
            char buff[255] = {0};
            snprintf(buff, sizeof(buff),
                     "    _num_filled/aver_size/K.V/pack/collision|last = %u/%.2lf/%s.%s/%zd|%.2lf%%,%.2lf%%",
                     _num_filled, static_cast<double>(_num_filled) / mbucket, typeid(KeyT).name(),
                     typeid(ValueT).name(), sizeof(_pairs[0]), collision * 100.0 / _num_filled,
                     last * 100.0 / _num_buckets);
#ifdef EMH_LOG
            static uint32_t ihashs = 0;
            EMH_LOG() << "hash_nums = " << ihashs++ << "|" << __FUNCTION__ << "|" << buff << std::endl;
#else
            puts(buff);
#endif
        }
#endif
    }

private:
    // Can we fit another element?
    bool check_expand_need() noexcept { return reserve(_num_filled, false); }

    // Prefetch for read operations (find)
    static void prefetch_read(char* ctrl) {
#ifndef EMH_NO_READ_PREFETCH
#if defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(static_cast<const void*>(ctrl), 0, 1);
#elif _WIN32 && defined(_M_ARM64)
        __prefetch(reinterpret_cast<const char*>(ctrl));
#elif _WIN32
        _mm_prefetch(reinterpret_cast<const char*>(ctrl), _MM_HINT_T0);
#endif
#else
        (void)ctrl;
#endif
    }

    // Prefetch for write operations (insert/erase)
    static void prefetch_write(char* ctrl) {
#ifndef EMH_NO_WRITE_PREFETCH
#if defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(static_cast<const void*>(ctrl), 1, 1);
#elif _WIN32 && defined(_M_ARM64)
        __prefetchw(reinterpret_cast<const char*>(ctrl));
#elif _WIN32
        _mm_prefetch(reinterpret_cast<const char*>(ctrl), _MM_HINT_T0);
#endif
#else
        (void)ctrl;
#endif
    }

    // Legacy function for backward compatibility
    static void prefetch_heap_block(char* ctrl) {
#ifndef EMH_NO_PREFETCH
#if defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(static_cast<const void*>(ctrl), 0, 1);
#elif _WIN32 && defined(_M_ARM64)
        __prefetch(reinterpret_cast<const char*>(ctrl));
#elif _WIN32
        _mm_prefetch(reinterpret_cast<const char*>(ctrl), _MM_HINT_T0);
#endif
#else
        (void)ctrl;
#endif
    }

    // Safe inline replacement for EMH_EMPTY macro:
    // evaluates the bucket index exactly once, avoiding UB on side-effecting args.
    EMH_INLINE bool emh_empty(const size_type n) const { return 0 > static_cast<int>(_index[n].next); }

    size_type slot_to_bucket(const size_type slot) const noexcept {
        size_type main_bucket;
        return find_slot_bucket(slot, main_bucket);
    }

    // very slow
    EMH_INLINE void erase_slot(const size_type sbucket, const size_type main_bucket) {
        const auto slot = _index[sbucket].slot & _mask;
        const auto last_slot = _num_filled - 1;
        // Find last_slot's bucket BEFORE erase_bucket modifies the chain
        const auto last_bucket = (slot == last_slot) ? sbucket : slot_to_bucket(last_slot);

        const auto ebucket = erase_bucket(sbucket, main_bucket);
        --_num_filled;
        if (EMH_LIKELY(slot != last_slot)) {
            // When sbucket == main_bucket, erase_bucket promotes next_bucket to
            // main_bucket. If last_bucket was next_bucket (== ebucket), the data
            // is now at main_bucket, so update main_bucket instead.
            const auto update_bucket = (last_bucket == ebucket && sbucket == main_bucket) ? main_bucket : last_bucket;

            _pairs[slot] = std::move(_pairs[last_slot]);
            _index[update_bucket].slot = slot | (_index[update_bucket].slot & ~_mask);
        }

        if (need_explicit_dtor())
            _pairs[last_slot].~value_type();

        _etail = INACTIVE;
        _index[ebucket] = {INACTIVE, 0};
#if EMH_HIGH_LOAD
        if (_ehead) {
            if (10 * _num_filled < 8 * _num_buckets)
                clear_empty();
            else if (ebucket)
                push_empty(ebucket);
        }
#endif
    }

    size_type erase_bucket(const size_type bucket, const size_type main_bucket) {
        const auto next_bucket = _index[bucket].next;
        if (bucket == main_bucket) {
            if (main_bucket != next_bucket) {
                const auto nbucket = _index[next_bucket].next;
                _index[main_bucket] = {(nbucket == next_bucket) ? main_bucket : nbucket, _index[next_bucket].slot};
            }
            return next_bucket;
        }

        const auto prev_bucket = find_prev_bucket(main_bucket, bucket);
        _index[prev_bucket].next = (bucket == next_bucket) ? prev_bucket : next_bucket;
        return bucket;
    }

    // Find the slot with this key, or return bucket size
    size_type find_slot_bucket(const size_type slot, size_type& main_bucket) const {
        const auto key_hash = hash_key(_pairs[slot].first);
        const auto bucket = main_bucket = size_type(key_hash & _mask);
        if (EMH_LIKELY(slot == (_index[bucket].slot & _mask)))
            return bucket;

        auto next_bucket = _index[bucket].next;
        while (true) {
            if (EMH_LIKELY(slot == (_index[next_bucket].slot & _mask)))
                return next_bucket;
            next_bucket = _index[next_bucket].next;
        }

        return INACTIVE;
    }

    // Find the slot with this key, or return bucket size
    template <typename K = KeyT> size_type find_filled_bucket(const K& key, uint64_t key_hash) const noexcept {
        const auto bucket = size_type(key_hash & _mask);
        const auto& idx = _index[bucket];
        auto next_bucket = idx.next;
        if (EMH_UNLIKELY(static_cast<int>(next_bucket) < 0))
            return INACTIVE;

        const auto slot = idx.slot & _mask;
        prefetch_read(reinterpret_cast<char*>(&_pairs[slot]));
        if (EMH_EQHASH(bucket, key_hash)) {
            if (EMH_LIKELY(_eq(key, _pairs[slot].first)))
                return bucket;
        }
        if (next_bucket == bucket)
            return INACTIVE;

        while (true) {
            if (EMH_EQHASH(next_bucket, key_hash)) {
                const auto eslot = _index[next_bucket].slot & _mask;
                if (EMH_LIKELY(_eq(key, _pairs[eslot].first)))
                    return next_bucket;
            }

            const auto nbucket = _index[next_bucket].next;
            if (nbucket == next_bucket)
                return INACTIVE;
            prefetch_read(reinterpret_cast<char*>(&_pairs[_index[nbucket].slot & _mask]));
            next_bucket = nbucket;
        }

        return INACTIVE;
    }

    // Find the slot with this key, or return bucket size
    template <typename K = KeyT> size_type find_filled_slot(const K& key) const noexcept {
        return find_filled_slot(key, hash_key(key));
    }

    template <typename K = KeyT> size_type find_filled_slot(const K& key, uint64_t key_hash) const noexcept {
        const auto bucket = size_type(key_hash & _mask);
        const auto& idx = _index[bucket];
        auto next_bucket = idx.next;
        if (static_cast<int>(next_bucket) < 0)
            return _num_filled;

        const auto slot = idx.slot & _mask;
        prefetch_read(reinterpret_cast<char*>(&_pairs[slot]));
        if (EMH_EQHASH(bucket, key_hash)) {
            if (EMH_LIKELY(_eq(key, _pairs[slot].first)))
                return slot;
        }
        if (next_bucket == bucket)
            return _num_filled;

        while (true) {
            if (EMH_EQHASH(next_bucket, key_hash)) {
                const auto eslot = _index[next_bucket].slot & _mask;
                if (EMH_LIKELY(_eq(key, _pairs[eslot].first)))
                    return eslot;
            }

            const auto nbucket = _index[next_bucket].next;
            if (nbucket == next_bucket)
                return _num_filled;
            prefetch_read(reinterpret_cast<char*>(&_pairs[_index[nbucket].slot & _mask]));
            next_bucket = nbucket;
        }

        return _num_filled;
    }

#if EMH_SORT
    size_type find_hash_bucket(const KeyT& key) const noexcept {
        const auto key_hash = hash_key(key);
        const auto bucket = size_type(key_hash & _mask);
        const auto next_bucket = _index[bucket].next;
        if (static_cast<int>(next_bucket) < 0)
            return END;

        auto slot = _index[bucket].slot & _mask;
        if (_eq(key, _pairs[slot++].first))
            return slot;
        else if (next_bucket == bucket)
            return END;

        while (true) {
            const auto& okey = _pairs[slot++].first;
            if (_eq(key, okey))
                return slot;

            const auto hasho = hash_key(okey);
            if ((hasho & _mask) != bucket)
                break;
            else if (hasho > key_hash)
                break;
            else if (EMH_UNLIKELY(slot >= _num_filled))
                break;
        }

        return END;
    }

    // only for find/can not insert
    size_type find_sorted_bucket(const KeyT& key) const noexcept {
        const auto key_hash = hash_key(key);
        const auto bucket = size_type(key_hash & _mask);
        const auto slots = static_cast<int>(_index[bucket].next);
        if (slots < 0 /**|| key < _pairs[slot].first*/)
            return END;

        const auto slot = _index[bucket].slot & _mask;
        auto ormask = _index[bucket].slot & ~_mask;
        auto hmask = static_cast<size_type>(key_hash) & ~_mask;
        if ((hmask | ormask) != ormask)
            return END;

        if (_eq(key, _pairs[slot].first))
            return slot;
        else if (slots == 1 || key < _pairs[slot].first)
            return END;

#if EMH_SORT
        if (key < _pairs[slot].first || key > _pairs[slots + slot - 1].first)
            return END;
#endif

        for (size_type i = 1; i < slots; ++i) {
            const auto& okey = _pairs[slot + i].first;
            if (_eq(key, okey))
                return slot + i;
        }

        return END;
    }
#endif

    // Relocate a "guest" bucket (occupying another key's main position) to an
    // empty slot. The split-index design stores the slot index separately, so
    // kickout only rewires the _index[] links — the dense _pairs[] array is
    // untouched, preserving iterator stability.
    //
    // before: kmain --> ... --> prev --> bucket --> next
    // after : kmain --> ... --> prev --> new_bucket --> next , bucket freed
    size_type kickout_bucket(const size_type kmain, const size_type bucket) noexcept {
        const auto next_bucket = _index[bucket].next;
        const auto new_bucket = find_empty_bucket(next_bucket, 2);
        const auto prev_bucket = find_prev_bucket(kmain, bucket);

        const auto last = next_bucket == bucket ? new_bucket : next_bucket;
        _index[new_bucket] = {last, _index[bucket].slot};

        _index[prev_bucket].next = new_bucket;
        _index[bucket].next = INACTIVE;

        return bucket;
    }

    // Core insert/lookup dispatcher using split-index chaining with kickout:
    //  1. If the main bucket is empty (INACTIVE), use it directly.
    //  2. If the main bucket holds the matching key, return it.
    //  3. If the main bucket holds a guest (key whose hash maps elsewhere),
    //     kick the guest out and claim the main bucket.
    //  4. Otherwise walk the collision chain: return the matching bucket, or
    //     append a new empty slot at the chain tail for a fresh insertion.
    template <typename K = KeyT> EMH_INLINE size_type find_or_allocate(const K& key, uint64_t key_hash) noexcept {
        const auto bucket = size_type(key_hash & _mask);
        const auto& idx = _index[bucket];
        auto next_bucket = idx.next;
        prefetch_write(reinterpret_cast<char*>(&_pairs[bucket]));
        if (static_cast<int>(next_bucket) < 0) {
#if EMH_HIGH_LOAD
            if (next_bucket != INACTIVE)
                pop_empty(bucket);
#endif
            return bucket;
        }

        const auto slot = idx.slot & _mask;
        if constexpr (is_trivial_eq_key()) {
            // Bitwise fold of tag check and key compare: one exit branch
            // (setcc-friendly) instead of two nested branches. Safe because a
            // tag mismatch with an equal key cannot happen for a consistent
            // hasher, so forcing _eq never changes the result.
            if (EMH_EQHASH(bucket, key_hash) & _eq(key, _pairs[slot].first))
                return bucket;
        } else if (EMH_EQHASH(bucket, key_hash)) {
            if (EMH_LIKELY(_eq(key, _pairs[slot].first)))
                return bucket;
        }

        // check current bucket_key is in main bucket or not
        const auto kmain = hash_bucket(_pairs[slot].first);
        if (kmain != bucket)
            return kickout_bucket(kmain, bucket);
        else if (next_bucket == bucket)
            return _index[next_bucket].next = find_empty_bucket(next_bucket, 1);

        uint32_t csize = 1;
        // find next linked bucket and check key
        while (true) {
            const auto eslot = _index[next_bucket].slot & _mask;
            if constexpr (is_trivial_eq_key()) {
                // same bitwise fold as the main-bucket check above
                if (EMH_EQHASH(next_bucket, key_hash) & _eq(key, _pairs[eslot].first))
                    return next_bucket;
            } else if (EMH_EQHASH(next_bucket, key_hash)) {
                if (EMH_LIKELY(_eq(key, _pairs[eslot].first)))
                    return next_bucket;
            }

            csize += 1;
            const auto nbucket = _index[next_bucket].next;
            if (nbucket == next_bucket)
                break;
            next_bucket = nbucket;
        }

        // find a empty and link it to tail
        const auto new_bucket = find_empty_bucket(next_bucket, csize);
        prefetch_write(reinterpret_cast<char*>(&_pairs[new_bucket]));
        return _index[next_bucket].next = new_bucket;
    }

    EMH_INLINE size_type find_unique_bucket(uint64_t key_hash) noexcept {
        const auto bucket = size_type(key_hash & _mask);
        auto next_bucket = _index[bucket].next;
        if (static_cast<int>(next_bucket) < 0) {
#if EMH_HIGH_LOAD
            if (next_bucket != INACTIVE)
                pop_empty(bucket);
#endif
            return bucket;
        }

        // check current bucket_key is in main bucket or not
        const auto kmain = hash_main(bucket);
        if (EMH_UNLIKELY(kmain != bucket))
            return kickout_bucket(kmain, bucket);
        else if (EMH_UNLIKELY(next_bucket != bucket))
            next_bucket = find_last_bucket(next_bucket);

        return _index[next_bucket].next = find_empty_bucket(next_bucket, 2);
    }

    /***
        Different probing techniques usually provide a trade-off between memory locality and avoidance of clustering.
        Since Robin Hood hashing is relatively resilient to clustering (both primary and secondary), linear probing is
    the most cache-friendly alternative is typically used.

        It's the core algorithm of this hash map with highly optimization/benchmark.
        normally linear probing is inefficient with high load factor, it use a new 3-way linear
        probing strategy to search empty slot. from benchmark even the load factor > 0.9, it's more 2-3 times faster
    than one-way search strategy.

        1. linear or quadratic probing a few cache line for less cache miss from input slot "bucket_from".
        2. the first  search slot from member variant "_last", init with 0 with linear probe
        3. the second search slot from calculated pos "(_num_filled + _last) & _mask", it's like a rand value
    ****/
    // key is not in this slot. Find a place to put it.
    EMH_INLINE size_type find_empty_bucket(const size_type bucket_from, uint32_t csize) noexcept {
        assert(_num_filled < _num_buckets); // must have empty slots
#if EMH_HIGH_LOAD
        if (_ehead)
            return pop_empty(_ehead);
#endif

        auto bucket = bucket_from;
        if (emh_empty(++bucket & _mask) || emh_empty(++bucket & _mask))
            return bucket & _mask;

#ifdef EMH_QUADRATIC
        constexpr size_type linear_probe_length = 2 + 2 * EMH_CACHE_LINE_SIZE / sizeof(Index);
        for (size_type offset = csize + 2, step = 4; offset <= linear_probe_length;) {
            bucket = (bucket_from + offset) & _mask;
            if (emh_empty(bucket) || emh_empty(++bucket))
                return bucket;
            offset += step; // 7/8. 12. 16
        }
#else
        constexpr size_type quadratic_probe_length = 6u;
        for (size_type offset = 1 + csize, step = 3u; step < quadratic_probe_length;) {
            bucket = (bucket_from + offset) & _mask;
            if (emh_empty(bucket) || emh_empty(++bucket))
                return bucket;
            offset += step++;
        }
#endif

        prefetch_write(reinterpret_cast<char*>(&_index[_last]));

        for (;;) {
#if EMH_PACK_TAIL
            // find empty bucket and skip next
            if (emh_empty(_last++)) // || emh_empty(_last++))
                return _last++ - 1;

            if (EMH_UNLIKELY(_last >= _num_buckets))
                _last = 0;

            auto medium = (_mask / 4 + _last++) & _mask;
            if (emh_empty(medium))
                return medium;
#else
            _last &= _mask;
            if (emh_empty(++_last)) // || emh_empty(++_last))
                return _last;

            auto medium = (_num_buckets / 2 + _last) & _mask;
            if (emh_empty(medium)) // || emh_empty(++medium))
                return medium;
#endif
        }
    }

    size_type find_last_bucket(size_type main_bucket) const {
        auto next_bucket = _index[main_bucket].next;
        if (next_bucket == main_bucket)
            return main_bucket;

        while (true) {
            const auto nbucket = _index[next_bucket].next;
            if (nbucket == next_bucket)
                return next_bucket;
            next_bucket = nbucket;
        }
    }

    size_type find_prev_bucket(const size_type main_bucket, const size_type bucket) const {
        auto next_bucket = _index[main_bucket].next;
        if (next_bucket == bucket)
            return main_bucket;

        while (true) {
            const auto nbucket = _index[next_bucket].next;
            if (nbucket == bucket)
                return next_bucket;
            next_bucket = nbucket;
        }
    }

    size_type hash_bucket(const KeyT& key) const noexcept { return static_cast<size_type>(hash_key(key)) & _mask; }

    size_type hash_main(const size_type bucket) const noexcept {
        const auto slot = _index[bucket].slot & _mask;
        return static_cast<size_type>(hash_key(_pairs[slot].first)) & _mask;
    }

#if EMH_INT_HASH
    static constexpr uint64_t KC = UINT64_C(11400714819323198485);
    static uint64_t hash64(uint64_t key) {
#if __SIZEOF_INT128__ && EMH_INT_HASH == 1
        __uint128_t r = key;
        r *= KC;
        return static_cast<uint64_t>(r >> 64) + static_cast<uint64_t>(r);
#elif EMH_INT_HASH == 2
        // MurmurHash3Mixer
        uint64_t h = key;
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccd;
        h ^= h >> 33;
        h *= 0xc4ceb9fe1a85ec53;
        h ^= h >> 33;
        return h;
#elif _WIN64 && EMH_INT_HASH == 1
        uint64_t high;
        return _umul128(key, KC, &high) + high;
#elif EMH_INT_HASH == 3
        auto ror = (key >> 32) | (key << 32);
        auto low = key * 0xA24BAED4963EE407ull;
        auto high = ror * 0x9FB21C651E98DF25ull;
        auto mix = low + high;
        return mix;
#elif EMH_INT_HASH == 1
        uint64_t r = key * UINT64_C(0xca4bcaa75ec3f625);
        return (r >> 32) + r;
#elif EMH_WYHASH64
        return emh_wyhash64(key, KC);
#else
        uint64_t x = key;
        x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
        x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
        x = x ^ (x >> 31);
        return x;
#endif
    }
#endif

#if EMH_WYHASH_HASH
    // #define WYHASH_CONDOM 1
    static uint64_t wymix(uint64_t A, uint64_t B) {
#if defined(__SIZEOF_INT128__)
        __uint128_t r = A;
        r *= B;
#if WYHASH_CONDOM2
        A ^= static_cast<uint64_t>(r);
        B ^= static_cast<uint64_t>(r >> 64);
#else
        A = static_cast<uint64_t>(r);
        B = static_cast<uint64_t>(r >> 64);
#endif

#elif defined(_MSC_VER) && defined(_M_X64)
#if WYHASH_CONDOM2
        uint64_t a, b;
        a = _umul128(A, B, &b);
        A ^= a;
        B ^= b;
#else
        A = _umul128(A, B, &B);
#endif
#else
        uint64_t ha = A >> 32, hb = B >> 32, la = static_cast<uint32_t>(A), lb = static_cast<uint32_t>(B), hi, lo;
        uint64_t rh = ha * hb, rm0 = ha * lb, rm1 = hb * la, rl = la * lb, t = rl + (rm0 << 32), c = t < rl;
        lo = t + (rm1 << 32);
        c += lo < t;
        hi = rh + (rm0 >> 32) + (rm1 >> 32) + c;
#if WYHASH_CONDOM2
        A ^= lo;
        B ^= hi;
#else
        A = lo;
        B = hi;
#endif
#endif
        return A ^ B;
    }

    // multiply and xor mix function, aka MUM
    static inline uint64_t wyr8(const uint8_t* p) {
        uint64_t v;
        memcpy(&v, p, 8);
        return v;
    }
    static inline uint64_t wyr4(const uint8_t* p) {
        uint32_t v;
        memcpy(&v, p, 4);
        return v;
    }
    static inline uint64_t wyr3(const uint8_t* p, size_t k) {
        return ((static_cast<uint64_t>(p[0])) << 16) | ((static_cast<uint64_t>(p[k >> 1])) << 8) | p[k - 1];
    }

    inline static const uint64_t secret[4] = {0x2d358dccaa6c78a5ull, 0x8bb84b93962eacc9ull, 0x4b33a62ed433d4a3ull,
                                              0x4d5a2da51de1aa47ull};

public:
    // wyhash main function https://github.com/wangyi-fudan/wyhash
    static uint64_t wyhashstr(const char* key, const size_t len) {
        uint64_t a = 0, b = 0, seed = secret[0];
        const uint8_t* p = reinterpret_cast<const uint8_t*>(key);
        if (EMH_LIKELY(len <= 16)) {
            if (len >= 8) {
                a = wyr8(p);
                b = wyr8(p + len - 8);
            } else if (EMH_LIKELY(len >= 4)) {
                a = wyr4(p);
                b = wyr4(p + len - 4);
            } else if (len) {
                a = wyr3(p, len);
            }
        } else {
            size_t i = len;
            if (EMH_UNLIKELY(i > 48)) {
                uint64_t see1 = seed, see2 = seed;
                if (i > 96) {
                    uint64_t see3 = seed, see4 = seed, see5 = seed;
                    do {
                        seed = wymix(wyr8(p) ^ secret[1], wyr8(p + 8) ^ seed);
                        see1 = wymix(wyr8(p + 16) ^ secret[2], wyr8(p + 24) ^ see1);
                        see2 = wymix(wyr8(p + 32) ^ secret[3], wyr8(p + 40) ^ see2);
                        see3 = wymix(wyr8(p + 48) ^ secret[0], wyr8(p + 56) ^ see3);
                        see4 = wymix(wyr8(p + 64) ^ secret[1], wyr8(p + 72) ^ see4);
                        see5 = wymix(wyr8(p + 80) ^ secret[2], wyr8(p + 88) ^ see5);
                        p += 96;
                        i -= 96;
                    } while (EMH_LIKELY(i > 96));
                    seed ^= see3 ^ see4 ^ see5;
                }
                while (i > 48) {
                    seed = wymix(wyr8(p) ^ secret[1], wyr8(p + 8) ^ seed);
                    see1 = wymix(wyr8(p + 16) ^ secret[2], wyr8(p + 24) ^ see1);
                    see2 = wymix(wyr8(p + 32) ^ secret[3], wyr8(p + 40) ^ see2);
                    p += 48;
                    i -= 48;
                }
                seed ^= see1 ^ see2;
                while (i > 16) {
                    seed = wymix(wyr8(p) ^ secret[1], wyr8(p + 8) ^ seed);
                    i -= 16;
                    p += 16;
                }
                auto tail = wymix(wyr8(p + i - 16) ^ secret[2], wyr8(p + i - 8) ^ secret[3]);
                return wymix(secret[1] ^ len, seed ^ tail);
            }
            while (EMH_UNLIKELY(i > 16)) {
                seed = wymix(wyr8(p) ^ secret[1], wyr8(p + 8) ^ seed);
                i -= 16;
                p += 16;
            }
            a = wyr8(p + i - 16);
            b = wyr8(p + i - 8);
        }

        return wymix(secret[1] ^ len, wymix(a ^ secret[1], b ^ seed));
    }
#endif

private:
    // Final avalanche mix for user-provided hashes, which may be weak (e.g. std::hash is
    // identity for integers on libstdc++), to prevent bucket clustering on low-entropy keys.
    // Bucket index and EMH_EQHASH fingerprint both come from the low bits of the hash, and
    // the multiply + xor-shift folds guarantee full-avalanche low bits.
    // Disabled by default; enable via -DEMH_FINAL_MIX.
#ifdef EMH_FINAL_MIX
    static uint64_t mix_hash(uint64_t h) {
        h ^= h >> 33;
        h *= UINT64_C(0xff51afd7ed558ccd);
        h ^= h >> 33;
        h *= UINT64_C(0xc4ceb9fe1a85ec53);
        h ^= h >> 33;
        return h;
    }
#else
    static uint64_t mix_hash(uint64_t h) { return h; }
#endif

    template <typename K> EMH_INLINE uint64_t hash_key(const K& key) const {
        if constexpr (std::is_integral<K>::value) {
#if EMH_INT_HASH
            return hash64(key);
#else
            return mix_hash(_hasher(key));
#endif
        } else if constexpr (is_string_family<K>::value) {
            // std::string, std::string_view, const char* and char arrays all
            // take this content-hash branch, so every form of the same text
            // hashes to the same value -- the consistency heterogeneous lookup
            // needs. NB: these types must never fall into the POD branch below,
            // which hashes raw bytes (a string_view's bytes include its
            // pointer, a char*'s its address).
            EMH_MSAN_UNPOISON(&key, sizeof(key));
            if constexpr (is_char_pointer<K>::value || is_char_array<K>::value) {
                const char* const cstr = key;
                const size_t len = strlen(cstr);
                EMH_MSAN_UNPOISON(cstr, len);
                (void)len;
#if EMH_WYHASH_HASH
                return wyhashstr(cstr, len);
#else
                return mix_hash(_hasher(cstr));
#endif
            } else {
                EMH_MSAN_UNPOISON(key.data(), key.size());
#if EMH_WYHASH_HASH
                return wyhashstr(key.data(), key.size());
#else
                return mix_hash(_hasher(key));
#endif
            }
        }
#if EMH_POD_HASH
        // A fixed-size trivially copyable key: hash its bytes with the built-in
        // wyhash, whose compile-time-length path reads 4-byte words so a lookup
        // of a key just written field by field store-forwards (see EMH_POD_HASH
        // above for the byte-equality contract this relies on).
        else if constexpr (std::is_trivially_copyable<K>::value &&
                           (sizeof(K) == 8 || sizeof(K) == 12 || sizeof(K) == 16)) {
            EMH_MSAN_UNPOISON(&key, sizeof(key));
            return emh_wyhash(reinterpret_cast<const char*>(&key), sizeof(K), 0);
        }
#endif
        else {
            return mix_hash(_hasher(key));
        }
    }

private:
    // Destroy elements and release both buffers using the allocators that
    // allocated them, leaving *this in the allocation-free empty state.
    void release_all() noexcept {
        clearkv();
        dealloc_bucket(_pairs, _pairs_capacity);
        dealloc_index(_index, _num_buckets);
        _index = empty_index();
        _pairs = nullptr;
        _mask = _num_buckets = _num_filled = 0;
        _pairs_capacity = 0;
        _last = 0;
#if EMH_HIGH_LOAD
        _ehead = 0;
#endif
        _etail = INACTIVE;
    }

    // Adopt rhs's storage and leave rhs empty (and safe to use) without
    // touching allocators, hasher or key_equal.
    void steal_storage_from(HashMap& rhs) noexcept {
        _index = rhs._index;
        _pairs = rhs._pairs;
        _mask = rhs._mask;
        _num_buckets = rhs._num_buckets;
        _num_filled = rhs._num_filled;
        _last = rhs._last;
#if EMH_HIGH_LOAD
        _ehead = rhs._ehead;
#endif
        _etail = rhs._etail;
        _pairs_capacity = rhs._pairs_capacity;
        rhs._index = empty_index();
        rhs._pairs = nullptr;
        rhs._mask = rhs._num_buckets = rhs._num_filled = 0;
        rhs._last = 0;
#if EMH_HIGH_LOAD
        rhs._ehead = 0;
#endif
        rhs._etail = INACTIVE;
        rhs._pairs_capacity = 0;
    }

    // Move rhs's elements into storage allocated with this map's allocators.
    // Requires *this to be empty with no storage of its own; on success rhs is
    // released.
    void move_elements_from(HashMap& rhs) {
        if (rhs._num_filled != 0) {
            rehash(rhs._num_filled + RESERVE_SLOTS);
            for (auto it = rhs.begin(); it != rhs.end(); ++it)
                (void)insert_unique_impl(std::move(it->first), std::move(it->second));
        }
        rhs.release_all();
    }

    // Copy rhs into *this, which must be an empty, initialized map.
    void copy_from(const HashMap& rhs) {
        _hasher = rhs._hasher;
        if (rhs.load_factor() > EMH_MIN_LOAD_FACTOR) {
            _pairs_capacity = rhs._pairs_capacity;
            _pairs = alloc_bucket(_pairs_capacity);
            _index = alloc_index(rhs._num_buckets);
            _num_buckets = rhs._num_buckets;
            clone(rhs);
        } else {
            max_load_factor(rhs.max_load_factor());
            if (rhs._num_filled != 0)
                rehash(rhs._num_filled + RESERVE_SLOTS);
            for (auto it = rhs.begin(); it != rhs.end(); ++it)
                (void)insert_unique_impl(it->first, it->second);
        }
    }

    Index* _index;
    value_type* _pairs;

    size_type _mask;
    size_type _num_buckets;
    size_type _num_filled;
    size_type _last;
#if EMH_HIGH_LOAD
    size_type _ehead;
#endif
    size_type _etail;
    size_type _pairs_capacity;
    uint32_t _mlf;
    EMH_NO_UNIQUE_ADDRESS HashT _hasher;
    EMH_NO_UNIQUE_ADDRESS EqT _eq;
    EMH_NO_UNIQUE_ADDRESS PairAlloc _pair_allocator;
    EMH_NO_UNIQUE_ADDRESS IndexAlloc _index_allocator;
};
} // namespace emhash8
