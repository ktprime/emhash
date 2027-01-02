// LICENSE:
// File revision: 1.2.0 (not the emhash library release version; see VERSION)
// https://github.com/ktprime/emhash/blob/master/include/emilib/emihmap1.hpp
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

#pragma once

#if defined(EMILIB1_META32)
// Opt-in indivi-style 32B metadata (16 slots + per-class overflow counters + 4-bit
// distances). Lookups are much faster (find_miss +58%, churn_find_miss +54%, string
// find_hit +13%) but writes pay for the bookkeeping (int64 insert -11%, insert_erase
// -34%, erase_all -15%), so it is not the default. See docs §5-AB.
#include <functional>
#include <memory>
#include "emihmap1m.hpp"

namespace emilib1 {
// The 32B-metadata implementation lives in its own namespace (emilib1m) so benchmarks can
// instantiate it next to the default map in one TU. This alias keeps the EMILIB1_META32
// A/B build source-compatible: emilib1::HashMap becomes the variant.
template <typename KeyT, typename ValueT, typename HashT = std::hash<KeyT>, typename EqT = std::equal_to<KeyT>,
          typename AllocT = std::allocator<std::pair<KeyT, ValueT>>>
using HashMap = emilib1m::HashMap<KeyT, ValueT, HashT, EqT, AllocT>;
} // namespace emilib1
#else

#include "config.h"

namespace emilib1 {

#ifndef EMH_DEFAULT_LOAD_FACTOR
constexpr static float EMH_DEFAULT_LOAD_FACTOR = 5.0f / 6.0f;
#endif
#ifndef EMH_MIN_LOAD_FACTOR
constexpr static float EMH_MIN_LOAD_FACTOR = 0.25f;
#endif
#ifndef EMH_MAX_LOAD_FACTOR
constexpr static float EMH_MAX_LOAD_FACTOR = 5.0f / 6.0f;
#endif

// The insert chain (emplace -> do_insert -> find_or_allocate) is force-inlined for
// clang only. clang leaves those calls out of line in this TU shape and loses
// ~11-14% on a fixed-size erase+insert loop without the hint; gcc already inlines
// them and regresses 4-8% when forced (bench/framework, small and large TU).
#ifndef EMILIB1_INSERT_INLINE
#if defined(__clang__)
#define EMILIB1_INSERT_INLINE EMH_INLINE
#else
#define EMILIB1_INSERT_INLINE inline
#endif
#endif

enum State : int8_t {
    EEMPTY = -128,
    EDELETE = EEMPTY + 1,
    EFILLED = EDELETE + 1,
    ESENTINEL = 127,
    STATE_BITS = 1,
};

#ifndef AVX2_EHASH
const static auto simd_empty = _mm_set1_epi8(EEMPTY);
const static auto simd_delete = _mm_set1_epi8(EDELETE);
const static auto simd_filled = _mm_set1_epi8(EFILLED);

#define SET1_EPI8 _mm_set1_epi8
#define SET1_EPI32 _mm_set1_epi32
#define LOAD_EPI8 _mm_loadu_si128
#define MOVEMASK_EPI8 _mm_movemask_epi8
#define CMPEQ_EPI8 _mm_cmpeq_epi8
#define CMPGT_EPI8 _mm_cmpgt_epi8
#else
const static auto simd_empty = _mm256_set1_epi8(EEMPTY);
const static auto simd_delete = _mm256_set1_epi8(EDELETE);
const static auto simd_filled = _mm256_set1_epi8(EFILLED);

#define SET1_EPI8 _mm256_set1_epi8
#define LOAD_EPI8 _mm256_loadu_si256
#define MOVEMASK_EPI8 _mm256_movemask_epi8
#define CMPEQ_EPI8 _mm256_cmpeq_epi8
#define CMPGT_EPI8 _mm256_cmpgt_epi8
#endif

// find filled or empty
constexpr static uint8_t simd_bytes = sizeof(simd_empty) / sizeof(uint8_t);
constexpr static uint8_t slot_size = simd_bytes - STATE_BITS;
constexpr static uint8_t group_index = simd_bytes - 1; //> 0
constexpr static uint32_t group_bmask = (1u << slot_size) - 1;

// The fingerprint vector: one aligned 16-byte load from the shared 4KB broadcast
// table (config.h) on the SSE2 width; SET1_EPI8 for wider vectors.
static EMH_INLINE decltype(simd_empty) fp_vector(int8_t fp) noexcept {
#if defined(AVX2_EHASH)
    return SET1_EPI8(fp);
#else
    return *reinterpret_cast<const __m128i*>(fp_broadcast.bytes[static_cast<unsigned char>(fp)]);
#endif
}

/// A cache-friendly hash table with open addressing, linear probing and power-of-two capacity
template <typename KeyT, typename ValueT, typename HashT = std::hash<KeyT>, typename EqT = std::equal_to<KeyT>,
          typename AllocT = std::allocator<std::pair<KeyT, ValueT>>>
class HashMap {
private:
    using htype = HashMap<KeyT, ValueT, HashT, EqT, AllocT>;

    using PairT = std::pair<const KeyT, ValueT>;
    using PairAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<PairT>;
    using PairAllocTraits = std::allocator_traits<PairAlloc>;
    constexpr static uint8_t MXLOAD_FACTOR = 5; // max_load = LOAD_FACTOR / (LOAD_FACTOR + 1)

public:
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wshadow"
#endif
    using size_t = uint32_t;
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
    using size_type = size_t;
    using value_type = PairT;
    using reference = PairT&;
    using const_reference = const PairT&;

    using mapped_type = ValueT;
    using val_type = ValueT;
    using key_type = KeyT;
    using hasher = HashT;
    using key_equal = EqT;
    using allocator_type = AllocT;

    // Spread the hasher output over the full bucket space instead of using its
    // low bits directly: weak/low-bit-focused hashers (and dense integer keys)
    // otherwise collapse every key into a small subset of home buckets.
    static EMH_INLINE size_t main_bucket_from_hash(uint64_t key_hash) noexcept {
        return static_cast<size_t>((key_hash * UINT64_C(0x9E3779B97F4A7C15)) >> 32);
    }

    template <typename UType, typename std::enable_if<!std::is_integral<UType>::value, int8_t>::type = 0>
    EMH_INLINE int8_t hash_key2(size_t& main_bucket, const UType& key) const {
        EMH_MSAN_UNPOISON(&key, sizeof(key));
        if constexpr (std::is_same<UType, std::string>::value) {
            EMH_MSAN_UNPOISON(key.data(), key.size());
        }
        const auto key_hash = _hasher(key);
        if constexpr (emilib_is_avalanching<HashT>::value) {
            const auto uhash = static_cast<uint64_t>(key_hash);
            main_bucket = static_cast<size_t>(uhash) & _mask & ~static_cast<size_t>(simd_bytes - 1);
            int h8;
            if constexpr (sizeof(key_hash) >= 8)
                h8 = static_cast<int>(uhash >> 56);
            else
                h8 = static_cast<int>((uhash >> 24) & 0xFF);
            return static_cast<int8_t>(h8 - 3 * (h8 >= 253) + static_cast<int>(EFILLED));
        } else {
            const auto mixed = static_cast<uint64_t>(key_hash) * UINT64_C(0x9E3779B97F4A7C15);
            main_bucket = static_cast<size_t>(mixed >> 32) & _mask & ~static_cast<size_t>(simd_bytes - 1);
            const auto h8 = static_cast<int>(mixed >> 56);
            return static_cast<int8_t>(h8 - 3 * (h8 >= 253) + static_cast<int>(EFILLED));
        }
    }

    template <typename UType, typename std::enable_if<std::is_integral<UType>::value, int8_t>::type = 0>
    EMH_INLINE int8_t hash_key2(size_t& main_bucket, const UType& key) const {
        EMH_MSAN_UNPOISON(&key, sizeof(key));
        const auto key_hash = _hasher(key);
        if constexpr (emilib_is_avalanching<HashT>::value) {
            const auto uhash = static_cast<uint64_t>(key_hash);
            main_bucket = static_cast<size_t>(uhash) & _mask & ~static_cast<size_t>(simd_bytes - 1);
            int h8;
            if constexpr (sizeof(key_hash) >= 8)
                h8 = static_cast<int>(uhash >> 56);
            else
                h8 = static_cast<int>((uhash >> 24) & 0xFF);
            return static_cast<int8_t>(h8 - 3 * (h8 >= 253) + static_cast<int>(EFILLED));
        } else {
            const auto mixed = static_cast<uint64_t>(key_hash) * UINT64_C(0x9E3779B97F4A7C15);
            main_bucket = static_cast<size_t>(mixed >> 32) & _mask & ~static_cast<size_t>(simd_bytes - 1);
            // Integral keys take the fingerprint from the raw key: with identity-like hashes
            // a top-bit fold of the hash collapses to one fingerprint for dense key ranges,
            // while the Fibonacci multiply keeps 253 distinct fingerprints independent of hasher.
            const auto key_mixed = static_cast<uint64_t>(key) * UINT64_C(0x9E3779B97F4A7C15);
            const auto h8 = static_cast<int>(key_mixed >> 56);
            return static_cast<int8_t>(h8 - 3 * (h8 >= 253) + static_cast<int>(EFILLED));
        }
    }

#if 1
#define bucket_to_slot(bucket) bucket
#else
    static inline constexpr size_t bucket_to_slot(size_t bucket) {
        return bucket / simd_bytes * slot_size + bucket % simd_bytes;
    }
#endif

    class const_iterator;
    class iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = PairT;
        using pointer = value_type*;
        using reference = value_type&;

        iterator() {}
        iterator(const htype* hash_map, size_t bucket) : _map(hash_map), _bucket(bucket) { init(); }
        iterator(const htype* hash_map, size_t bucket, bool) : _map(hash_map), _bucket(bucket) { _bmask = _from = 0; }

        void init() {
            _from = (_bucket / simd_bytes) * simd_bytes;
            const auto bucket_count = _map->bucket_count();
            if (_bucket < bucket_count) {
                _bmask = _map->filled_mask(_from);
                _bmask &= static_cast<size_t>(~((1ull << (_bucket % simd_bytes)) - 1));
            } else {
                _bmask = 0;
            }
        }

        size_t operator-(const iterator& r) const { return _bucket - r._bucket; }

        size_t bucket() const { return _bucket; }

        iterator& operator++() {
            goto_next_element();
            return *this;
        }

        iterator operator++(int) {
            iterator old(*this);
            goto_next_element();
            return old;
        }

        reference operator*() const { return _map->_pairs[bucket_to_slot(_bucket)]; }
        pointer operator->() const { return _map->_pairs + bucket_to_slot(_bucket); }

        bool operator==(const iterator& rhs) const { return _bucket == rhs._bucket; }
        bool operator!=(const iterator& rhs) const { return _bucket != rhs._bucket; }
        bool operator==(const const_iterator& rhs) const { return _bucket == rhs._bucket; }
        bool operator!=(const const_iterator& rhs) const { return _bucket != rhs._bucket; }

    private:
        void goto_next_element() {
            _bmask &= _bmask - 1;
            if (_bmask != 0) {
                _bucket = _from + CTZ(_bmask);
                return;
            }

            do {
                _bmask = _map->filled_mask(_from += simd_bytes);
            } while (_bmask == 0);

            _bucket = _from + CTZ(_bmask);
        }

    public:
        const htype* _map;
        size_t _bmask = 0;
        size_t _bucket;
        size_t _from;
    };

    class const_iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = const PairT;
        using pointer = value_type*;
        using reference = value_type&;

        const_iterator(const iterator& it) // implicit: std containers require iterator -> const_iterator
            : _map(it._map), _bmask(it._bmask), _bucket(it._bucket), _from(it._from) {}
        const_iterator(const htype* hash_map, size_t bucket) : _map(hash_map), _bucket(bucket) { init(); }
        const_iterator(const htype* hash_map, size_t bucket, bool) : _map(hash_map), _bucket(bucket) {
            _bmask = _from = 0;
        }

        void init() {
            _from = (_bucket / simd_bytes) * simd_bytes;
            const auto bucket_count = _map->bucket_count();
            if (_bucket < bucket_count) {
                _bmask = _map->filled_mask(_from);
                _bmask &= static_cast<size_t>(~((1ull << (_bucket % simd_bytes)) - 1));
            } else {
                _bmask = 0;
            }
        }

        size_t bucket() const { return _bucket; }

        size_t operator-(const const_iterator& r) const { return _bucket - r._bucket; }

        const_iterator& operator++() {
            goto_next_element();
            return *this;
        }

        const_iterator operator++(int) {
            const_iterator old(*this);
            goto_next_element();
            return old;
        }

        reference operator*() const { return _map->_pairs[bucket_to_slot(_bucket)]; }
        pointer operator->() const { return _map->_pairs + bucket_to_slot(_bucket); }

        bool operator==(const iterator& rhs) const { return _bucket == rhs._bucket; }
        bool operator!=(const iterator& rhs) const { return _bucket != rhs._bucket; }
        bool operator==(const const_iterator& rhs) const { return _bucket == rhs._bucket; }
        bool operator!=(const const_iterator& rhs) const { return _bucket != rhs._bucket; }

    private:
        void goto_next_element() {
            _bmask &= _bmask - 1;
            if (_bmask != 0) {
                _bucket = _from + CTZ(_bmask);
                return;
            }

            do {
                _bmask = _map->filled_mask(_from += simd_bytes);
            } while (_bmask == 0);

            _bucket = _from + CTZ(_bmask);
        }

    public:
        const htype* _map;
        size_t _bmask = 0;
        size_t _bucket;
        size_t _from;
    };

    // ------------------------------------------------------------------------

    explicit HashMap(size_t n = 4, float lf = EMH_DEFAULT_LOAD_FACTOR) noexcept {
        (void)lf; // load factor is fixed at 5/6 in emihmap1; parameter kept for API parity
        rehash(n);
    }

    explicit HashMap(const AllocT& alloc) noexcept : _alloc(alloc) { rehash(4); }

    HashMap(size_t n, const AllocT& alloc) noexcept : _alloc(alloc) { rehash(n); }

    HashMap(size_t n, float lf, const AllocT& alloc) noexcept : _alloc(alloc) {
        (void)lf; // load factor is fixed at 5/6 in emihmap1; parameter kept for API parity
        rehash(n);
    }

    HashMap(const HashMap& other)
        : _hasher(other._hasher), _eq(other._eq),
          _alloc(PairAllocTraits::select_on_container_copy_construction(other._alloc)) {
        clone(other);
    }

    HashMap(const HashMap& other, const AllocT& alloc) : _hasher(other._hasher), _eq(other._eq), _alloc(alloc) {
        clone(other);
    }

    HashMap(HashMap&& other) noexcept {
        if (this != &other) {
            swap(other);
        }
    }

    HashMap(HashMap&& other, const AllocT& alloc) noexcept : _alloc(alloc) {
        if (this != &other) {
            swap(other);
        }
    }

    HashMap(std::initializer_list<value_type> il) noexcept {
        rehash(static_cast<size_t>(il.size()));
        for (auto it = il.begin(); it != il.end(); ++it)
            insert(*it);
    }

    template <class InputIt> HashMap(InputIt first, InputIt last, size_t bucket_count = 4) noexcept {
        rehash(static_cast<size_t>(std::distance(first, last)) + bucket_count);
        for (; first != last; ++first)
            insert(*first);
    }

    HashMap& operator=(const HashMap& other) {
        if (this != &other) {
            if constexpr (PairAllocTraits::propagate_on_container_copy_assignment::value) {
                HashMap tmp(other, other.get_allocator());
                swap(tmp);
            } else {
                clone(other);
            }
        }
        return *this;
    }

    HashMap& operator=(HashMap&& other) noexcept {
        if (this != &other) {
            swap(other);
            other.clear();
        }
        return *this;
    }

    ~HashMap() noexcept {
        clear_data();
        _num_filled = 0;
        release_buffers();
    }

    [[nodiscard]] allocator_type get_allocator() const noexcept { return allocator_type(_alloc); }

    void clone(const HashMap& other) {
        if (this == &other)
            return;

        if (other.size() == 0) {
            clear();
            if (_num_buckets == 0)
                rehash(simd_bytes);
            return;
        }

        if constexpr (is_trivially_copyable()) {
            if (other._num_buckets != _num_buckets) {
                release_buffers();
                _num_filled = 0;
                rehash(other._num_buckets);
            }
            // The copy overwrites the full pair and state storage, so no clear_meta()
            // pass is needed when reusing an existing buffer.
            const auto pairs_size = (1 + bucket_to_slot(_num_buckets)) * sizeof(PairT);
            memcpy(reinterpret_cast<char*>(_pairs), reinterpret_cast<const char*>(other._pairs), pairs_size);
            const auto state_size = (simd_bytes + _num_buckets) * sizeof(State);
            memcpy(_states, other._states, state_size);
            _num_filled = other._num_filled;
            return;
        }

        clear();

        if (other._num_buckets != _num_buckets) {
            // Release the old buffers BEFORE zeroing _num_buckets: deallocation element
            // counts are derived from it, so it must still hold the old capacity here.
            release_buffers();
            _num_filled = 0;
            rehash(other._num_buckets);
        }

        for (auto it = other.cbegin(); it.bucket() != _num_buckets; ++it) {
            const auto bucket = it.bucket();
            emh_construct_noexcept([&] { new (_pairs + bucket_to_slot(bucket)) PairT(*it); });
            _states[bucket] = other._states[bucket];
            ++_num_filled;
        }
        _num_filled = other._num_filled;

        const auto state_size = (simd_bytes + _num_buckets) * sizeof(State);
        memcpy(_states, other._states, state_size);
    }

    void swap(HashMap& other) noexcept {
        std::swap(_hasher, other._hasher);
        std::swap(_eq, other._eq);
        std::swap(_alloc, other._alloc);
        std::swap(_states, other._states);
        std::swap(_pairs, other._pairs);
        std::swap(_num_buckets, other._num_buckets);
        std::swap(_num_filled, other._num_filled);
        std::swap(_mask, other._mask);
    }

    // -------------------------------------------------------------

    iterator begin() noexcept { return {this, find_filled_slot(0)}; }

    const_iterator cbegin() const noexcept { return {this, find_filled_slot(0)}; }

    const_iterator begin() const noexcept { return cbegin(); }

    iterator end() noexcept { return {this, _num_buckets, false}; }

    const_iterator cend() const noexcept { return {this, _num_buckets, false}; }

    const_iterator end() const noexcept { return cend(); }

    size_t size() const noexcept { return _num_filled; }

    bool empty() const noexcept { return _num_filled == 0; }

    // Returns the number of buckets.
    size_t bucket_count() const noexcept { return _num_buckets; }

    /// Returns average number of elements per bucket.
    float load_factor() const noexcept {
        return _num_buckets ? static_cast<float>(_num_filled) / static_cast<float>(bucket_to_slot(_num_buckets)) : 0.0f;
    }

    inline constexpr float max_load_factor() const noexcept { return EMH_MAX_LOAD_FACTOR; }
    inline constexpr float min_load_factor() const noexcept { return EMH_MIN_LOAD_FACTOR; }
    inline constexpr void max_load_factor(float) noexcept {}

    hasher hash_function() const noexcept { return _hasher; }
    key_equal key_eq() const noexcept { return _eq; }

    constexpr uint64_t max_size() const { return 1ull << (sizeof(_num_buckets) * 8 - 1); }
    constexpr uint64_t max_bucket_count() const { return max_size(); }

    // ------------------------------------------------------------

    template <typename K = KeyT> EMH_INLINE iterator find(const K& key) noexcept {
        return {this, find_filled_bucket(key)};
    }

    template <typename K = KeyT> EMH_INLINE const_iterator find(const K& key) const noexcept {
        return {this, find_filled_bucket(key)};
    }

    template <typename K = KeyT> EMH_INLINE bool contains(const K& key) const noexcept {
        return find_filled_bucket(key) != _num_buckets;
    }

    template <typename K = KeyT> size_t count(const K& key) const noexcept {
        return find_filled_bucket(key) != _num_buckets;
    }

    template <typename K = KeyT> ValueT& at(const K& key) {
        const auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            EMH_CRASH();
        return _pairs[bucket].second;
    }

    template <typename K = KeyT> const ValueT& at(const K& key) const {
        const auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            EMH_CRASH();
        return _pairs[bucket].second;
    }

#ifndef EMH_NO_NONSTD_API
    /// Returns the matching ValueT* or nullptr if k isn't found.
    template <typename K = KeyT> ValueT* try_get(const K& key) noexcept {
        auto bucket = find_filled_bucket(key);
        return bucket == _num_buckets ? nullptr : &_pairs[bucket_to_slot(bucket)].second;
    }

    /// Const version of the above
    template <typename K = KeyT> const ValueT* try_get(const K& key) const noexcept {
        auto bucket = find_filled_bucket(key);
        return bucket == _num_buckets ? nullptr : &_pairs[bucket_to_slot(bucket)].second;
    }

    /// set value if key exists
    template <typename K = KeyT>
    bool try_set(const K& key, const ValueT& val) noexcept(std::is_nothrow_copy_assignable<ValueT>::value) {
        const auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            return false;
        _pairs[bucket_to_slot(bucket)].second = val;
        return true;
    }

    /// set value if key exists (move)
    template <typename K = KeyT>
    bool try_set(const K& key, ValueT&& val) noexcept(std::is_nothrow_move_assignable<ValueT>::value) {
        const auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            return false;
        _pairs[bucket_to_slot(bucket)].second = std::move(val);
        return true;
    }
#endif

    template <typename Con> bool operator==(const Con& rhs) const noexcept {
        if (size() != rhs.size())
            return false;

        for (auto it = begin(), last = end(); it != last; ++it) {
            auto oi = rhs.find(it->first);
            if (oi == rhs.end() || it->second != oi->second)
                return false;
        }
        return true;
    }

    template <typename Con> bool operator!=(const Con& rhs) const noexcept { return !(*this == rhs); }

    void merge(HashMap& rhs) noexcept {
        if (this == &rhs)
            return;
        if (empty()) {
            *this = std::move(rhs);
            return;
        }

        for (auto rit = rhs.begin(); rit != rhs.end();) {
            auto fit = find(rit->first);
            if (fit == end()) {
                insert_unique_impl(rit->first, std::move(rit->second));
                rhs.erase(rit++);
            } else {
                ++rit;
            }
        }
    }

    // -----------------------------------------------------

    /// Returns a pair consisting of an iterator to the inserted element
    /// (or to the element that prevented the insertion)
    /// and a bool denoting whether the insertion took place.
    template <typename K, typename V>
    EMILIB1_INSERT_INLINE std::pair<iterator, bool> do_insert(K&& key, V&& val) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        const auto slot = bucket_to_slot(bucket);
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + slot) PairT(std::forward<K>(key), std::forward<V>(val)); });
            _num_filled++;
        }
        return {{this, bucket, false}, bempty};
    }

    EMILIB1_INSERT_INLINE std::pair<iterator, bool> do_insert(const value_type& value) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(value.first, bempty);
        const auto slot = bucket_to_slot(bucket);
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + slot) PairT(value); });
            _num_filled++;
        }
        return {{this, bucket, false}, bempty};
    }

    EMILIB1_INSERT_INLINE std::pair<iterator, bool> do_insert(value_type&& value) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(value.first, bempty);
        const auto slot = bucket_to_slot(bucket);
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + slot) PairT(std::move(value)); });
            _num_filled++;
        }
        return {{this, bucket, false}, bempty};
    }

    template <class... Args> EMILIB1_INSERT_INLINE std::pair<iterator, bool> emplace(Args&&... args) {
        if constexpr (sizeof...(Args) == 2) {
            return do_insert(std::forward<Args>(args)...);
        } else if constexpr (sizeof...(Args) == 1) {
            return insert(std::forward<Args>(args)...);
        } else {
            return do_insert(value_type(std::forward<Args>(args)...));
        }
    }

    // hint is ignored (the underlying open-addressing layout cannot use it); kept for API parity
    template <class... Args> iterator emplace_hint(const_iterator, Args&&... args) noexcept {
        return emplace(std::forward<Args>(args)...).first;
    }

    EMILIB1_INSERT_INLINE std::pair<iterator, bool> insert(value_type&& value) noexcept {
        return do_insert(std::move(value));
    }

    EMILIB1_INSERT_INLINE std::pair<iterator, bool> insert(const value_type& value) noexcept {
        return do_insert(value);
    }

    template <typename P, typename = std::enable_if_t<std::is_constructible<value_type, P&&>::value &&
                                                      !std::is_same<std::decay_t<P>, value_type>::value>>
    std::pair<iterator, bool> insert(P&& value) {
        return do_insert(value_type(std::forward<P>(value)));
    }

    iterator insert(const_iterator hint, const value_type& value) noexcept {
        (void)hint;
        return do_insert(value).first;
    }

    iterator insert(const_iterator hint, value_type&& value) noexcept {
        (void)hint;
        return do_insert(std::move(value)).first;
    }

    template <typename P, typename = std::enable_if_t<std::is_constructible<value_type, P&&>::value>>
    iterator insert(const_iterator hint, P&& value) {
        (void)hint;
        return insert(std::forward<P>(value)).first;
    }

    // SFINAE-constrained to real iterators: a bare insert(3, 4) must be a
    // compile error instead of dereferencing ints as range iterators
    template <typename Iter, typename = decltype(*std::declval<Iter&>())> void insert(Iter beginc, Iter endc) noexcept {
        rehash(static_cast<size_t>(endc - beginc) + _num_filled);
        for (; beginc != endc; ++beginc)
            do_insert(beginc->first, beginc->second);
    }

    template <class... Args> std::pair<iterator, bool> try_emplace(const KeyT& key, Args&&... args) noexcept {
        return do_insert(key, std::forward<Args>(args)...);
    }

    template <class... Args> std::pair<iterator, bool> try_emplace(KeyT&& key, Args&&... args) noexcept {
        return do_insert(std::forward<KeyT>(key), std::forward<Args>(args)...);
    }

    void insert(std::initializer_list<value_type> ilist) noexcept {
        rehash(static_cast<size_t>(ilist.size()) + _num_filled);
        for (auto it = ilist.begin(); it != ilist.end(); ++it)
            (void)do_insert(*it);
    }

private:
    template <typename K, typename V> size_t insert_unique_impl(K&& key, V&& val, bool grow = true) noexcept {
        if (grow)
            check_expand_need();

        size_t main_bucket;
        const auto key_h2 = hash_key2(main_bucket, key);
        const auto bucket = find_empty_slot(main_bucket, main_bucket, 0);

        set_states(bucket, key_h2);
        emh_construct_noexcept(
            [&] { new (_pairs + bucket_to_slot(bucket)) PairT(std::forward<K>(key), std::forward<V>(val)); });
        _num_filled++;
        return bucket;
    }

    size_t insert_unique_impl(const value_type& value) noexcept {
        return insert_unique_impl(value.first, value.second);
    }

public:
#ifndef EMH_NO_NONSTD_API
    template <typename K, typename V> size_t insert_unique(K&& key, V&& val) noexcept {
        return insert_unique_impl(std::forward<K>(key), std::forward<V>(val));
    }

    size_t insert_unique(const value_type& value) noexcept { return insert_unique_impl(value); }

    template <typename K, typename V> size_t insert_unique2(K&& key, V&& val) noexcept {
        return insert_unique_impl(std::forward<K>(key), std::forward<V>(val), false);
    }
#endif

    template <class M> std::pair<iterator, bool> insert_or_assign(const KeyT& key, M&& val) {
        return do_assign(key, std::forward<M>(val));
    }
    template <class M> std::pair<iterator, bool> insert_or_assign(KeyT&& key, M&& val) {
        return do_assign(std::move(key), std::forward<M>(val));
    }

    template <typename K, typename V> std::pair<iterator, bool> do_assign(K&& key, V&& val) {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        const auto slot = bucket_to_slot(bucket);
        // Check if inserting a new val rather than overwriting an old entry
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + slot) PairT(std::forward<K>(key), std::forward<V>(val)); });
            _num_filled++;
        } else {
            _pairs[slot].second = std::forward<V>(val);
        }

        return {{this, bucket, false}, bempty};
    }

#ifndef EMH_NO_NONSTD_API
    bool set_get(const KeyT& key, const ValueT& val, ValueT& oldv) {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        const auto slot = bucket_to_slot(bucket);
        /* Check if inserting a new value rather than overwriting an old entry */
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + slot) PairT(key, val); });
            _num_filled++;
        } else {
            oldv = _pairs[slot].second;
        }
        return bempty;
    }
#endif

    EMH_INLINE ValueT& operator[](const KeyT& key) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        const auto slot = bucket_to_slot(bucket);
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + slot) PairT(key, std::move(ValueT())); });
            _num_filled++;
        }

        return _pairs[slot].second;
    }

    ValueT& operator[](KeyT&& key) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        const auto slot = bucket_to_slot(bucket);
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + slot) PairT(std::move(key), std::move(ValueT())); });
            _num_filled++;
        }

        return _pairs[slot].second;
    }

    // -------------------------------------------------------

    /// Erase an element from the hash table.
    /// return false if element was not found
    size_t erase(const KeyT& key) noexcept {
        auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            return 0;

        _erase(bucket);
        return 1;
    }

    // erase returning the iterator to the next element (advancing before the erase
    // keeps the walk on the same code path as a normal ++ traversal)
    iterator erase(const const_iterator& cit) noexcept {
        iterator next(this, cit._bucket);
        ++next;
        _erase(cit._bucket);
        return next;
    }

    iterator erase(iterator it) noexcept {
        iterator next = it;
        ++next;
        _erase(it._bucket);
        return next;
    }

    // iterator-shaped fast erase; the raw bucket form is private (an int key
    // would silently convert to a bucket index and erase the wrong element)
    void _erase(const const_iterator& cit) noexcept { _erase(cit._bucket); }

    iterator erase(const_iterator first, const_iterator last) {
        auto iend = cend();
        auto next = first;
        for (; next != last && next != iend;)
            erase(next++);

        return {this, next.bucket()};
    }

    template <typename Pred> size_t erase_if(Pred pred) noexcept {
        auto old_size = size();
        for (auto it = begin(), last = end(); it != last;) {
            if (pred(*it))
                erase(it++);
            else
                ++it;
        }
        return old_size - size();
    }

    static constexpr bool need_explicit_dtor() {
        return !(std::is_trivially_destructible<KeyT>::value && std::is_trivially_destructible<ValueT>::value);
    }

    static constexpr bool is_trivially_copyable() {
        return (std::is_trivially_copyable<KeyT>::value && std::is_trivially_copyable<ValueT>::value);
    }

    void clear_meta() noexcept {
        // init empty tombstone
        std::fill_n(_states, _num_buckets, State::EEMPTY);
        // set filled tombstone
        std::fill_n(_states + _num_buckets, simd_bytes, State::ESENTINEL);
        assert(_num_buckets >= simd_bytes);
        for (size_t src_bucket = group_index; src_bucket < _num_buckets; src_bucket += simd_bytes)
            _states[src_bucket] = _states[src_bucket - STATE_BITS + 1] = 0;
        _num_filled = 0;
    }

    void clear_data() noexcept {
        if constexpr (need_explicit_dtor()) {
            for (auto it = begin(); _num_filled; ++it) {
                const auto bucket = it.bucket();
                _pairs[bucket_to_slot(bucket)].~PairT();
                _num_filled -= 1;
            }
        }
    }

    static uint64_t states_offset_for(uint64_t buckets) noexcept {
        const auto pairs_bytes =
            (1 + static_cast<uint64_t>(bucket_to_slot(static_cast<size_t>(buckets)))) * sizeof(PairT);
        return (pairs_bytes + 63) & ~UINT64_C(63);
    }

    static uint64_t block_pair_elems(uint64_t buckets) noexcept {
        const auto total = states_offset_for(buckets) + static_cast<uint64_t>(simd_bytes) + buckets;
        return (total + sizeof(PairT) - 1) / sizeof(PairT);
    }

    static int8_t* states_from_pairs(PairT* pairs, uint64_t buckets) noexcept {
        return reinterpret_cast<int8_t*>(reinterpret_cast<char*>(pairs) + states_offset_for(buckets));
    }

    void release_buffers() noexcept {
        if (_pairs != nullptr) {
            PairAllocTraits::deallocate(_alloc, _pairs, block_pair_elems(_num_buckets));
            _pairs = nullptr;
        }
        _states = nullptr;
        _num_buckets = _mask = 0;
    }

    /// Remove all elements, keeping full capacity.
    void clear() noexcept {
        if (_num_filled) {
            clear_data();
            clear_meta();
        }
        _num_filled = 0;
    }

    void shrink_to_fit() noexcept { rehash(_num_filled + _num_filled / MXLOAD_FACTOR + 1); }

    bool reserve(size_t num_elems) noexcept {
        size_t required_buckets = num_elems + num_elems / MXLOAD_FACTOR;
        if (EMH_LIKELY(required_buckets < _num_buckets))
            return false;

        rehash(required_buckets + 2);
        return true;
    }

    void dump_statics() const {
        size_t off[256] = {0};
        for (size_t i = 0; i < _num_buckets; i += simd_bytes)
            off[group_probe(i)]++;

        size_t total = 0, sums = 0;
        for (size_t i = 0; i < 256; i++) {
            if (off[i] != 0) {
                total += off[i];
                sums += static_cast<size_t>(off[i]) * (i + 1);
                printf("\n%3d %8d %.5lf %3.3lf%%", i, off[i], 1.0 * off[i] / (_num_buckets / simd_bytes),
                       100.0 * total / (_num_buckets / simd_bytes));
            }
        }
        printf(", 2ss load_factor = %.3f average probe group length PGL = %.4lf\n", load_factor(), 1.0 * sums / total);
    }

    /// Make room for this many elements
    void rehash(size_t num_elems) noexcept {
        const size_t required_buckets = num_elems;
        if (required_buckets < _num_filled)
            return;

#if EMH_STATIS
        if (_num_filled > EMH_STATIS)
            dump_statics();
#endif

        auto num_buckets = _num_filled > (1u << 16) ? (1u << 16) : simd_bytes;
        while (num_buckets < required_buckets) {
            num_buckets *= 2;
        }

        assert(num_buckets < max_size() && num_buckets > _num_filled);

        const auto pairs_size = (1 + bucket_to_slot(num_buckets)) * sizeof(PairT);

        auto* new_pairs = PairAllocTraits::allocate(_alloc, block_pair_elems(num_buckets));
        auto* new_state = states_from_pairs(new_pairs, num_buckets);

        auto old_num_filled = _num_filled;
        auto old_states = _states;
        auto old_pairs = _pairs;
        auto old_buckets = _num_buckets;

        _num_filled = 0;
        _num_buckets = num_buckets;
        _mask = num_buckets - 1;
        _states = new_state;
        _pairs = new_pairs;

        // fill last packet zero (tail sentinel for SIMD scan termination)
        // Only the _states ESENTINEL marker is needed; key/value of the sentinel
        // are never accessed, so no placement-new is required for non-trivial types.
        if constexpr (is_trivially_copyable())
            memset(reinterpret_cast<char*>(_pairs + pairs_size / sizeof(PairT) - 1), 0, sizeof(_pairs[0]));

        clear_meta();

        // Scan the old state array group-wise: one SIMD compare skips an empty group
        // instead of testing every bucket byte with a scalar branch.
        const auto old_groups = old_buckets / simd_bytes;
        for (size_t g = 0; g < old_groups && _num_filled < old_num_filled; ++g) {
            const auto vec = LOAD_EPI8(reinterpret_cast<decltype(&simd_empty)>(old_states + g * simd_bytes));
            auto mask = static_cast<uint32_t>(MOVEMASK_EPI8(CMPGT_EPI8(vec, simd_delete))) & group_bmask;
            while (mask != 0 && _num_filled < old_num_filled) {
                const auto src_bucket = g * simd_bytes + CTZ(mask);
                mask &= mask - 1;
                auto& src_pair = old_pairs[bucket_to_slot(src_bucket)];

                size_t main_bucket;
                const auto key_h2 = hash_key2(main_bucket, src_pair.first);
                const auto bucket = find_empty_slot(main_bucket, main_bucket, 0);
                set_states(bucket, key_h2);
                const auto slot = bucket_to_slot(bucket);
                emh_construct_noexcept([&] { new (_pairs + slot) PairT(std::move(src_pair)); });
                _num_filled++;
                if constexpr (need_explicit_dtor())
                    src_pair.~PairT();
            }
        }

        if (old_pairs != nullptr)
            PairAllocTraits::deallocate(_alloc, old_pairs, block_pair_elems(old_buckets));
    }

private:
    // raw-bucket fast erase (private: an int key argument would silently
    // convert to a bucket index and erase the wrong element)
    void _erase(size_t bucket) noexcept {
        _num_filled -= 1;
        if constexpr (need_explicit_dtor()) {
            const auto slot = bucket_to_slot(bucket);
            _pairs[slot].~PairT();
        }
        // EDELETE and EEMPTY are equivalent for every probe/mask check; only the
        // group's last slot (checked by group_has_empty) distinguishes them, and a
        // filled bucket being erased is never that EEMPTY marker. So a plain store
        // keeps group_has_empty's invariant without a branch.
        _states[bucket] = State::EDELETE;
    }

    // Can we fit another element?
    inline void check_expand_need() { reserve(_num_filled); }

    // Prefetch for read operations (find). Active by default: emilib1 has a 15/16-slot
    // group and a comparatively long per-group probe step, so overlapping the pair-line
    // fetch with the SIMD metadata scan measurably helps the find path. Define
    // EMILIB1_NO_FIND_PREFETCH to disable.
    inline static void prefetch_read(char* ctrl) {
#if !defined(EMILIB1_NO_FIND_PREFETCH)
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
        _mm_prefetch(reinterpret_cast<const char*>(ctrl), _MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(static_cast<const void*>(ctrl));
#endif
#else
        (void)ctrl;
#endif
    }

    // Prefetch for write operations (insert/erase)
    inline static void prefetch_write(char* ctrl) {
#ifndef EMH_NO_WRITE_PREFETCH
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
        _mm_prefetch(reinterpret_cast<const char*>(ctrl), _MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(static_cast<const void*>(ctrl), 1, 1);
#endif
#else
        (void)ctrl;
#endif
    }

    // Legacy function for backward compatibility
    inline static void prefetch_heap_block(char* ctrl) {
#ifndef EMH_NO_PREFETCH
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
        _mm_prefetch(reinterpret_cast<const char*>(ctrl), _MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(static_cast<const void*>(ctrl));
#endif
#else
        (void)ctrl;
#endif
    }

    inline bool group_has_empty(size_t bucket) const noexcept {
        const auto gbucket = bucket / simd_bytes * simd_bytes;
        return _states[gbucket + slot_size - 1] == State::EEMPTY;
    }

    inline size_t group_probe(size_t gbucket) const noexcept {
        const auto offset = static_cast<uint8_t>(_states[gbucket + group_index]);
#if EMH_SAFE_PSL
        if (EMH_UNLIKELY(offset > 128))
            return static_cast<size_t>(offset - 127) * 128;
#endif
        return offset;
    }

    inline void set_group_probe(size_t gbucket, int group_offset) noexcept {
#if EMH_SAFE_PSL
        _states[gbucket + group_index] = group_offset <= 128 ? group_offset : 128 + group_offset / 128;
#else
        _states[gbucket + group_index] = static_cast<int8_t>(group_offset);
#endif
    }

    inline void set_states(size_t ebucket, int8_t key_h2) noexcept { _states[ebucket] = key_h2; }

    inline size_t get_next_bucket(size_t next_bucket, size_t offset) const noexcept {
#if EMH_PSL_LINEAR == 1
        if (offset < 7) // || _num_buckets < 32 * simd_bytes)
            next_bucket += simd_bytes * offset;
        else
            next_bucket += ((_num_buckets / 8 / simd_bytes) | 1) * simd_bytes;
#else
        next_bucket += 3 * simd_bytes;
        if (next_bucket >= _num_buckets)
            next_bucket += simd_bytes;
#endif
        return next_bucket & _mask;
    }

    // Find the bucket with this key, or return (size_t)-1
    template <typename K> EMH_INLINE size_t find_filled_bucket(const K& key) const noexcept {
        size_t main_bucket, offset = 0;
        const auto filled = fp_vector(hash_key2(main_bucket, key));
        auto next_bucket = main_bucket;
        const auto max_probe = group_probe(main_bucket);

        do {
            const auto vec = LOAD_EPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[next_bucket]));
            auto maskf = static_cast<uint32_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, filled))) & group_bmask;
            if (maskf) {
                prefetch_read(reinterpret_cast<char*>(&_pairs[bucket_to_slot(next_bucket)]));
                do {
                    const auto fbucket = next_bucket + CTZ(maskf);
                    const auto slot = bucket_to_slot(fbucket);
                    if (EMH_LIKELY(_eq(_pairs[slot].first, key)))
                        return fbucket;
                } while (maskf &= maskf - 1);
            }

            if (offset >= max_probe)
                return _num_buckets;
            next_bucket = get_next_bucket(next_bucket, ++offset);
        } while (true);
    }

    // Find the bucket with this key, or return a good empty bucket to place the key in.
    // In the latter case, the bucket is expected to be filled.
    template <typename K> EMILIB1_INSERT_INLINE size_t find_or_allocate(const K& key, bool& bnew) noexcept {
        size_t required_buckets = _num_filled + _num_filled / MXLOAD_FACTOR;
        if (EMH_UNLIKELY(required_buckets >= _num_buckets))
            rehash(required_buckets + 2);

        constexpr size_t chole = static_cast<size_t>(-1);
        size_t main_bucket;
        size_t hole = chole, offset = 0u;

        const auto key_h2 = hash_key2(main_bucket, key);
        prefetch_write(reinterpret_cast<char*>(&_pairs[bucket_to_slot(main_bucket)]));
        const auto filled = fp_vector(key_h2);
        auto next_bucket = main_bucket;
        const auto max_probe = group_probe(main_bucket);

        do {
            const auto vec = LOAD_EPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[next_bucket]));
            auto maskf = static_cast<uint32_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, filled))) & group_bmask;

            // 1. find filled
            while (maskf != 0) {
                const auto fbucket = next_bucket + CTZ(maskf);
                const auto slot = bucket_to_slot(fbucket);
                if (_eq(_pairs[slot].first, key)) {
                    bnew = false;
                    return fbucket;
                }
                maskf &= maskf - 1;
            }

            if (hole == chole) {
                // 2. find empty/deleted
                const auto maskd = static_cast<size_t>(MOVEMASK_EPI8(CMPGT_EPI8(simd_filled, vec))) & group_bmask;
                if (group_has_empty(next_bucket)) {
                    hole = next_bucket + CTZ(maskd);
                    set_states(hole, key_h2);
                    return hole;
                } else if (maskd != 0) {
                    hole = next_bucket + CTZ(maskd);
                }
            }
            // 3. next round
            if (offset >= max_probe)
                break;
            next_bucket = get_next_bucket(next_bucket, ++offset);
        } while (true);

        if (hole != chole) {
            set_states(hole, key_h2);
            return hole;
        }

        const auto ebucket = find_empty_slot(main_bucket, next_bucket, static_cast<int>(offset));
        set_states(ebucket, key_h2);

        return ebucket;
    }

    inline size_t empty_delete(size_t gbucket) const noexcept {
        const auto vec = LOAD_EPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[gbucket]));
        return static_cast<size_t>(MOVEMASK_EPI8(CMPGT_EPI8(simd_filled, vec)));
    }

    inline size_t filled_mask(size_t gbucket) const noexcept {
        const auto vec = LOAD_EPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[gbucket]));
        return static_cast<size_t>(MOVEMASK_EPI8(CMPGT_EPI8(vec, simd_delete))) & group_bmask;
    }

    // gbucket--->kbucket--->next_bucket|  kick_bucket--->next_bucket--->gbucket
    size_t find_empty_slot(size_t gbucket, size_t next_bucket, int offset) noexcept {
        for (;;) {
            const auto maske = empty_delete(next_bucket) & group_bmask;
            if (maske != 0) {
                const auto probe = CTZ(maske) + next_bucket;
                set_group_probe(gbucket, offset); // bugs for unique
                return probe;
            }
            next_bucket = get_next_bucket(next_bucket, static_cast<size_t>(++offset));
        }
    }

    size_t find_filled_slot(size_t next_bucket) const noexcept {
        if (EMH_UNLIKELY(_num_filled == 0))
            return _num_buckets;
        // next_bucket -= next_bucket % simd_bytes;
        for (;;) {
            const auto maske = filled_mask(next_bucket);
            if (maske != 0)
                return next_bucket + CTZ(maske);
            next_bucket += simd_bytes;
        }
    }

private:
    // Data first, then the small 32-bit counters, then the empty functors/allocators at the
    // tail: the empty objects take one byte each and would otherwise force 8 bytes of
    // padding in front of the pointers. Keeping them last overlaps that byte with the
    // struct's own tail padding, so sizeof shrinks 40 -> 32 with no layout change to the
    // hot fields.
    int8_t* _states = nullptr;
    PairT* _pairs = nullptr;
    size_t _num_buckets = 0;
    size_t _mask = 0; // _num_buckets minus one
    size_t _num_filled = 0;
    HashT _hasher;
    EqT _eq;
    PairAlloc _alloc;
};

} // namespace emilib1

#endif // EMILIB1_META32
