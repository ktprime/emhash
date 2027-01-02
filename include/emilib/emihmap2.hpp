// LICENSE:
// File revision: 1.2.0 (not the emhash library release version; see VERSION)
// https://github.com/ktprime/emhash/blob/master/include/emilib/emihmap2.hpp
//
// Licensed under the MIT License <http://opensource.org/licenses/MIT>.
// SPDX-License-Identifier: MIT
// Copyright (c) 2021-2025 Huang Yuanbing & bailuzhou AT 163.com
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

#include "config.h"

namespace emilib2 {

// The insert chain (emplace -> do_insert -> find_or_allocate) is force-inlined for
// clang only: clang leaves those calls out of line in this TU shape and loses
// ~7-9% on a fixed-size erase+insert loop without the hint, while gcc already
// inlines them and does not benefit (bench/framework, small and large TU).
#if defined(__clang__)
#define EMILIB2_INSERT_INLINE EMH_INLINE
#else
#define EMILIB2_INSERT_INLINE inline
#endif

enum State : int8_t {
    EEMPTY = -128,
    EDELETE = EEMPTY + 1,
    ESENTINEL = EEMPTY + 2,
    EFILLED = EEMPTY + 3,
};

#ifndef EMH_DEFAULT_LOAD_FACTOR
constexpr static float EMH_DEFAULT_LOAD_FACTOR = 0.84f;
#endif
constexpr static float EMH_MIN_LOAD_FACTOR = 0.25f;
constexpr static float EMH_MAX_LOAD_FACTOR = 0.999f;

constexpr static uint8_t MAP_BITS = 253;
#if EMH_SAFE_PSL == 2
using OffsetType = uint16_t;
#else
using OffsetType = uint8_t;
#endif
constexpr static OffsetType EMPTY_OFFSET = 0;

// Optional lightweight instrumentation for measuring how often the separate
// offset array is consulted. Disabled by default (no code or overhead).
#if defined(EMILIB2_OFFSET_STATS) && EMILIB2_OFFSET_STATS
struct OffsetStats {
    uint64_t find_calls = 0;
    uint64_t find_offset_ops = 0;
    uint64_t allocate_calls = 0;
    uint64_t allocate_offset_ops = 0;
    uint64_t offset_calls = 0;
};
inline OffsetStats g_offset_stats;
#endif

// Offset bounds are stored one OffsetType per OFFSET_STEP buckets (uint8_t by
// default, uint16_t when EMH_SAFE_PSL == 2). Override with
// -DEMH_OFFSET_STEP=N (N in {4,8,16,...}) for A/B analysis; default 8.
#if EMH_OFFSET_STEP == 0
constexpr static uint8_t OFFSET_STEP = 8;
#else
constexpr static uint8_t OFFSET_STEP = EMH_OFFSET_STEP;
#endif

#if !defined(AVX2_EHASH)
const static auto simd_empty = _mm_set1_epi8(EEMPTY);
const static auto simd_delete = _mm_set1_epi8(EDELETE);
const static auto simd_sentinel = _mm_set1_epi8(ESENTINEL);

constexpr static uint8_t simd_bytes = sizeof(simd_empty) / sizeof(uint8_t);

#define SET1_EPI8 _mm_set1_epi8
#define SET1_EPI32 _mm_set1_epi32
#define LOAD_UEPI8 _mm_loadu_si128
#define MOVEMASK_EPI8 _mm_movemask_epi8
#define CMPEQ_EPI8 _mm_cmpeq_epi8
#define CMPGT_EPI8 _mm_cmpgt_epi8
#elif defined(AVX2_EHASH)
const static auto simd_empty = _mm256_set1_epi8(EEMPTY);
const static auto simd_delete = _mm256_set1_epi8(EDELETE);
const static auto simd_sentinel = _mm256_set1_epi8(ESENTINEL);
constexpr static uint8_t simd_bytes = sizeof(simd_empty) / sizeof(uint8_t);

#define SET1_EPI8 _mm256_set1_epi8
#define SET1_EPI32 _mm256_set1_epi32
#define LOAD_UEPI8 _mm256_loadu_si256
#define MOVEMASK_EPI8 _mm256_movemask_epi8
#define CMPEQ_EPI8 _mm256_cmpeq_epi8
#define CMPGT_EPI8 _mm256_cmpgt_epi8

#elif defined(AVX512_EHASH)
const static auto simd_empty = _mm512_set1_epi8(EEMPTY);
const static auto simd_delete = _mm512_set1_epi8(EDELETE);
constexpr static uint8_t simd_bytes = sizeof(simd_empty) / sizeof(uint8_t);

#define SET1_EPI8 _mm512_set1_epi8
#define LOAD_UEPI8 _mm512_loadu_si512
#define MOVEMASK_EPI8 _mm512_movemask_epi8 // avx512 error
#define CMPEQ_EPI8 _mm512_test_epi8_mask
#define CMPGT_EPI8 _mm512_cmpgt_epi8
#endif

#if EMH_AVX_ITERATOR == 1 || AVX2_EHASH // use avx2 to find filled bucket to accerate iterator
#define EMH_ITERATOR_BITS 32
const static auto simd2_delete = _mm256_set1_epi8(EDELETE);
const static auto simd2_filled = _mm256_set1_epi8(EFILLED);
#else
#define EMH_ITERATOR_BITS 16
#endif

/// A cache-friendly hash table with open addressing, linear probing and power-of-two capacity
template <typename KeyT, typename ValueT, typename HashT = std::hash<KeyT>, typename EqT = std::equal_to<KeyT>,
          typename AllocT = std::allocator<std::pair<KeyT, ValueT>>>
class HashMap {
private:
    using htype = HashMap<KeyT, ValueT, HashT, EqT, AllocT>;

    using PairT = std::pair<const KeyT, ValueT>;
    using PairAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<PairT>;
    using PairAllocTraits = std::allocator_traits<PairAlloc>;

public:
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wshadow"
#endif
    using size_t = uint32_t; // intentionally shadows global size_t for 32-bit compact storage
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

    // Map a Fibonacci-mixed 64-bit value to one of the 253 fingerprint values
    // [EFILLED, EFILLED + 252] with a top-byte fold instead of a modulo/mul-high.
    static EMH_INLINE int8_t fingerprint_from_mixed(uint64_t mixed) noexcept {
        const auto fp = static_cast<int>(mixed >> 56);
        return static_cast<int8_t>(fp - 3 * (fp >= 253) + static_cast<int>(EFILLED));
    }

    // Spread the hasher output over the full bucket space instead of using its
    // low bits directly: weak/low-bit-focused hashers (and dense integer keys)
    // otherwise collapse every key into a small subset of home buckets, turning
    // the probe sequence into long strides across the table.
    static EMH_INLINE uint64_t mix_hash(uint64_t key_hash) noexcept { return key_hash * UINT64_C(0x9E3779B97F4A7C15); }

    static EMH_INLINE size_t main_bucket_from_hash(uint64_t key_hash) noexcept {
        return static_cast<size_t>(mix_hash(key_hash) >> 32);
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
            main_bucket = static_cast<size_t>(uhash) & _mask;
            int h8;
            if constexpr (sizeof(key_hash) >= 8)
                h8 = static_cast<int>(uhash >> 56);
            else
                h8 = static_cast<int>((uhash >> 24) & 0xFF);
            return static_cast<int8_t>(h8 - 3 * (h8 >= 253) + static_cast<int>(EFILLED));
        } else {
            const auto mixed = static_cast<uint64_t>(key_hash) * UINT64_C(0x9E3779B97F4A7C15);
            main_bucket = static_cast<size_t>(mixed >> 32) & _mask;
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
            main_bucket = static_cast<size_t>(uhash) & _mask;
            int h8;
            if constexpr (sizeof(key_hash) >= 8)
                h8 = static_cast<int>(uhash >> 56);
            else
                h8 = static_cast<int>((uhash >> 24) & 0xFF);
            return static_cast<int8_t>(h8 - 3 * (h8 >= 253) + static_cast<int>(EFILLED));
        } else {
            const auto mixed = static_cast<uint64_t>(key_hash) * UINT64_C(0x9E3779B97F4A7C15);
            main_bucket = static_cast<size_t>(mixed >> 32) & _mask;
            // Fingerprint from the raw key (Fibonacci multiply + top-byte fold) so it
            // stays independent of the hasher; `mixed` must stay uint64_t.
            const auto key_mixed = static_cast<uint64_t>(key) * UINT64_C(0x9E3779B97F4A7C15);
            const auto h8 = static_cast<int>(key_mixed >> 56);
            return static_cast<int8_t>(h8 - 3 * (h8 >= 253) + static_cast<int>(EFILLED));
        }
    }

    class const_iterator;
    class iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = PairT;
        using pointer = value_type*;
        using reference = value_type&;

        iterator() {}
        iterator(const const_iterator& it) : _map(it._map), _bucket(it._bucket), _bmask(it._bmask), _from(it._from) {}

#if EMH_ITER_SAFE
        iterator(const htype* hash_map, size_t bucket) : _map(hash_map), _bucket(bucket) { init(); }
#else
        iterator(const htype* hash_map, size_t bucket) : _map(hash_map), _bucket(bucket) {
            _bmask = 0;
            _from = static_cast<size_t>(-1);
        }
#endif

        void init() {
            _from = (_bucket / EMH_ITERATOR_BITS) * EMH_ITERATOR_BITS;
            const auto bucket_count = _map->bucket_count();
            if (_bucket < bucket_count) {
                _bmask = _map->filled_mask(_from);
                _bmask &= static_cast<size_t>(~((1ul << (_bucket % EMH_ITERATOR_BITS)) - 1));
            } else {
                _bmask = 0;
            }
        }

        size_t operator-(const iterator& r) const { return _bucket - r._bucket; }

        size_t bucket() const { return _bucket; }

        iterator& operator++() {
#ifndef EMH_ITER_SAFE
            if (_from == static_cast<size_t>(-1))
                init();
#endif
            goto_next_element();
            return *this;
        }

        iterator operator++(int) {
#ifndef EMH_ITER_SAFE
            if (_from == static_cast<size_t>(-1))
                init();
#endif
            iterator old(*this);
            goto_next_element();
            return old;
        }

        reference operator*() const { return _map->_pairs[_bucket]; }
        pointer operator->() const { return _map->_pairs + _bucket; }

        bool operator==(const iterator& rhs) const { return _bucket == rhs._bucket; }
        bool operator!=(const iterator& rhs) const { return _bucket != rhs._bucket; }
        bool operator==(const const_iterator& rhs) const { return _bucket == rhs._bucket; }
        bool operator!=(const const_iterator& rhs) const { return _bucket != rhs._bucket; }

    private:
        void goto_next_element() {
            _bmask &= _bmask - 1;
            if (_bmask) {
                _bucket = _from + CTZ(_bmask);
                return;
            }

            do {
                _bmask = _map->filled_mask(_from += EMH_ITERATOR_BITS);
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
            : _map(it._map), _bmask(it._bmask), _bucket(it._bucket), _from(it._from) {
            init();
        }
        const_iterator(const htype* hash_map, size_t bucket) : _map(hash_map), _bucket(bucket) { init(); }

        void init() {
            _from = (_bucket / EMH_ITERATOR_BITS) * EMH_ITERATOR_BITS;
            const auto bucket_count = _map->bucket_count();
            if (_bucket < bucket_count) {
                _bmask = _map->filled_mask(_from);
                _bmask &= static_cast<size_t>(~((1ul << (_bucket % EMH_ITERATOR_BITS)) - 1));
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

        reference operator*() const { return _map->_pairs[_bucket]; }
        pointer operator->() const { return _map->_pairs + _bucket; }

        bool operator==(const iterator& rhs) const { return _bucket == rhs._bucket; }
        bool operator!=(const iterator& rhs) const { return _bucket != rhs._bucket; }
        bool operator==(const const_iterator& rhs) const { return _bucket == rhs._bucket; }
        bool operator!=(const const_iterator& rhs) const { return _bucket != rhs._bucket; }

    private:
        void goto_next_element() {
            _bmask &= _bmask - 1;
            if (_bmask) {
                _bucket = _from + CTZ(_bmask);
                return;
            }

            do {
                _bmask = _map->filled_mask(_from += EMH_ITERATOR_BITS);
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

    explicit HashMap(size_t n = 4, float lf = EMH_DEFAULT_LOAD_FACTOR) {
        _mlf = static_cast<uint32_t>((1 << 28) / lf);
        rehash(n);
    }

    explicit HashMap(const AllocT& alloc) : _alloc(alloc) { rehash(4); }

    HashMap(size_t n, const AllocT& alloc) : _alloc(alloc) { rehash(n); }

    HashMap(size_t n, float lf, const AllocT& alloc) : _alloc(alloc) {
        _mlf = static_cast<uint32_t>((1 << 28) / lf);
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

    HashMap(HashMap&& other) noexcept { swap(other); }

    HashMap(HashMap&& other, const AllocT& alloc) noexcept : _alloc(alloc) { swap(other); }

    HashMap(std::initializer_list<value_type> il) {
        rehash(static_cast<size_t>(il.size()));
        for (auto it = il.begin(); it != il.end(); ++it)
            insert(*it);
    }

    template <class InputIt> HashMap(InputIt first, InputIt last, size_t bucket_count = 4) {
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
            _mlf = other._mlf;
            if (_num_buckets == 0)
                rehash(4);
            return;
        }

        if constexpr (is_trivially_copyable()) {
            if (other._num_buckets != _num_buckets) {
                // Release the old block BEFORE zeroing _num_buckets: the deallocation element
                // count is derived from it, so it must still hold the old capacity here.
                release_buffers();
                _num_filled = 0;
                allocate_storage(other._num_buckets);
            }
            // Pairs, states and offsets form one contiguous block: copy it in a single shot.
            const auto block_bytes = block_pair_elems(_num_buckets) * sizeof(PairT);
            memcpy(reinterpret_cast<char*>(_pairs), reinterpret_cast<const char*>(other._pairs), block_bytes);
            _num_filled = other._num_filled;
            _mlf = other._mlf;
            return;
        }

        // Non-trivial pairs: destroy old values before reusing or releasing the block.
        clear_data();
        _num_filled = 0;
        if (other._num_buckets != _num_buckets) {
            release_buffers();
            allocate_storage(other._num_buckets);
        }

        for (auto it = other.cbegin(); it.bucket() < _num_buckets; ++it) {
            const auto bucket = it.bucket();
            emh_construct_noexcept([&] { new (_pairs + bucket) PairT(*it); });
            ++_num_filled;
        }
        _num_filled = other._num_filled;
        _mlf = other._mlf;
        const auto state_size = _num_buckets + state_tail_bytes();
        memcpy(_states, other._states, state_size * sizeof(_states[0]));
        memcpy(_offset, other._offset, offset_alloc_size(_num_buckets) * sizeof(_offset[0]));
    }

    void swap(HashMap& other) noexcept {
        std::swap(_hasher, other._hasher);
        std::swap(_eq, other._eq);
        std::swap(_alloc, other._alloc);
        std::swap(_states, other._states);
        std::swap(_pairs, other._pairs);
        std::swap(_num_buckets, other._num_buckets);
        std::swap(_num_filled, other._num_filled);
        std::swap(_offset, other._offset);
        std::swap(_mask, other._mask);
        std::swap(_mlf, other._mlf);
    }

    // -------------------------------------------------------------

    iterator begin() noexcept { return {this, find_first_slot(0)}; }

    const_iterator cbegin() const noexcept { return {this, find_first_slot(0)}; }

    const_iterator begin() const noexcept { return cbegin(); }

    iterator end() noexcept { return {this, _num_buckets}; }

    const_iterator cend() const noexcept { return {this, _num_buckets}; }

    const_iterator end() const noexcept { return cend(); }

    size_t size() const noexcept { return _num_filled; }

    bool empty() const noexcept { return _num_filled == 0; }

    size_t bucket_count() const noexcept { return _num_buckets; }

    float load_factor() const noexcept {
        return _num_buckets ? static_cast<float>(_num_filled) / static_cast<float>(_num_buckets) : 0.0f;
    }

    inline constexpr float max_load_factor() const { return EMH_MAX_LOAD_FACTOR; }
    inline constexpr float min_load_factor() const { return EMH_MIN_LOAD_FACTOR; }
    inline constexpr void max_load_factor(float mlf) noexcept {
        if (mlf <= max_load_factor() && mlf > min_load_factor())
            _mlf = static_cast<uint32_t>((1 << 28) / mlf);
    }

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
    template <typename K = KeyT> ValueT* try_get(const K& key) noexcept {
        auto bucket = find_filled_bucket(key);
        return bucket == _num_buckets ? nullptr : &_pairs[bucket].second;
    }

    template <typename K = KeyT> const ValueT* try_get(const K& key) const noexcept {
        auto bucket = find_filled_bucket(key);
        return bucket == _num_buckets ? nullptr : &_pairs[bucket].second;
    }

    template <typename K = KeyT>
    bool try_set(const K& key, const ValueT& val) noexcept(std::is_nothrow_copy_assignable<ValueT>::value) {
        const auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            return false;
        _pairs[bucket].second = val;
        return true;
    }

    template <typename K = KeyT>
    bool try_set(const K& key, ValueT&& val) noexcept(std::is_nothrow_move_assignable<ValueT>::value) {
        const auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            return false;
        _pairs[bucket].second = std::move(val);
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
                insert_unique_impl(rit->first, std::move(rit->second), true);
                rhs.erase(rit++);
            } else {
                ++rit;
            }
        }
    }

    // -----------------------------------------------------

    template <typename K, typename V>
    EMILIB2_INSERT_INLINE std::pair<iterator, bool> do_insert(K&& key, V&& val) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);

        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + bucket) PairT(std::forward<K>(key), std::forward<V>(val)); });
            _num_filled++;
        }
        return {{this, bucket}, bempty};
    }

    EMILIB2_INSERT_INLINE std::pair<iterator, bool> do_insert(const value_type& value) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(value.first, bempty);
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + bucket) PairT(value); });
            _num_filled++;
        }
        return {{this, bucket}, bempty};
    }

    EMILIB2_INSERT_INLINE std::pair<iterator, bool> do_insert(value_type&& value) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(value.first, bempty);
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + bucket) PairT(std::move(value)); });
            _num_filled++;
        }
        return {{this, bucket}, bempty};
    }

    template <class... Args> EMILIB2_INSERT_INLINE std::pair<iterator, bool> emplace(Args&&... args) {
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

    EMILIB2_INSERT_INLINE std::pair<iterator, bool> insert(value_type&& value) noexcept {
        return do_insert(std::move(value));
    }

    EMILIB2_INSERT_INLINE std::pair<iterator, bool> insert(const value_type& value) noexcept {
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
    template <typename K, typename V> size_t insert_unique_impl(K&& key, V&& val, bool grow) noexcept {
        if (grow) {
            const auto required_buckets = static_cast<size_t>(static_cast<uint64_t>(_num_filled) * _mlf >> 28);
            if (required_buckets >= _num_buckets)
                rehash(required_buckets + 2);
        }

        size_t main_bucket;
        const auto key_h2 = hash_key2(main_bucket, key);
        prefetch_heap_block(reinterpret_cast<char*>(&_pairs[main_bucket]));
        const auto bucket = find_empty_slot(main_bucket, main_bucket, 0, get_offset(main_bucket));

        set_states(bucket, key_h2);
        emh_construct_noexcept([&] { new (_pairs + bucket) PairT(std::forward<K>(key), std::forward<V>(val)); });
        _num_filled++;
        return bucket;
    }

    size_t insert_unique_impl(const value_type& value) noexcept {
        return insert_unique_impl(value.first, value.second, true);
    }

public:
#ifndef EMH_NO_NONSTD_API
    template <typename K, typename V> size_t insert_unique(K&& key, V&& val) noexcept {
        return insert_unique_impl(std::forward<K>(key), std::forward<V>(val), true);
    }

    size_t insert_unique(const value_type& value) noexcept { return insert_unique_impl(value); }

    template <typename K, typename V> size_t insert_unique2(K&& key, V&& val) noexcept {
        return insert_unique_impl(std::forward<K>(key), std::forward<V>(val), false);
    }
#endif

    template <class M> std::pair<iterator, bool> insert_or_assign(const KeyT& key, M&& val) noexcept {
        return do_assign(key, std::forward<M>(val));
    }

    template <class M> std::pair<iterator, bool> insert_or_assign(KeyT&& key, M&& val) noexcept {
        return do_assign(std::move(key), std::forward<M>(val));
    }

    template <typename K, typename V> std::pair<iterator, bool> do_assign(K&& key, V&& val) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);

        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + bucket) PairT(std::forward<K>(key), std::forward<V>(val)); });
            _num_filled++;
        } else {
            _pairs[bucket].second = std::forward<V>(val);
        }

        return {{this, bucket}, bempty};
    }

#ifndef EMH_NO_NONSTD_API
    bool set_get(const KeyT& key, const ValueT& val, ValueT& oldv) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        /* Check if inserting a new value rather than overwriting an old entry */
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + bucket) PairT(key, val); });
            _num_filled++;
        } else {
            oldv = _pairs[bucket].second;
        }
        return bempty;
    }
#endif

    EMH_INLINE ValueT& operator[](const KeyT& key) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + bucket) PairT(key, std::move(ValueT())); });
            _num_filled++;
        }

        return _pairs[bucket].second;
    }

    ValueT& operator[](KeyT&& key) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        if (bempty) {
            emh_construct_noexcept([&] { new (_pairs + bucket) PairT(std::move(key), std::move(ValueT())); });
            _num_filled++;
        }

        return _pairs[bucket].second;
    }

    // -------------------------------------------------------

    EMH_INLINE size_t erase(const KeyT& key) noexcept {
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

    iterator erase(const_iterator first, const_iterator last) noexcept {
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
        std::fill_n(_states, _num_buckets, State::EEMPTY);
        std::fill_n(_offset, offset_alloc_size(_num_buckets), EMPTY_OFFSET);
        _num_filled = 0;
    }

    void release_buffers() noexcept {
        if (_pairs != nullptr) {
            PairAllocTraits::deallocate(_alloc, _pairs, block_pair_elems(_num_buckets));
            _pairs = nullptr;
            _states = nullptr;
            _offset = nullptr;
        }
        _num_buckets = _mask = 0;
    }

    // Allocate the single [pairs][states][offsets] block without initializing it.
    // Callers either memcpy a complete block over it (trivial clone) or fill it themselves.
    void allocate_storage(uint64_t num_buckets) {
        auto* new_pairs = PairAllocTraits::allocate(_alloc, block_pair_elems(num_buckets));
        auto* new_data = reinterpret_cast<char*>(new_pairs);
        _pairs = new_pairs;
        _states = reinterpret_cast<decltype(_states)>(new_data + (num_buckets + 1) * sizeof(PairT));
        _offset = reinterpret_cast<decltype(_offset)>(_states + states_alloc_size(num_buckets));
        _num_buckets = static_cast<size_t>(num_buckets);
        _mask = _num_buckets - 1;
    }

    void clear_data() noexcept {
        if (need_explicit_dtor() && _num_filled) {
            for (auto it = begin(); _num_filled; ++it) {
                const auto bucket = it.bucket();
                _pairs[bucket].~PairT();
                _num_filled -= 1;
            }
        }
    }

    void clear() noexcept {
        if (_num_filled) {
            clear_data();
            clear_meta();
        }
    }

    void shrink_to_fit() noexcept { rehash(_num_filled + 1); }

    bool reserve(size_t num_elems) {
        const size_t required_buckets = static_cast<size_t>(static_cast<uint64_t>(num_elems) * _mlf >> 28);
        if (EMH_LIKELY(required_buckets < _num_buckets))
            return false;

        rehash(required_buckets + 2);
        return true;
    }

    void dump_statics() const {
#if EMH_SAFE_PSL == 2
        constexpr size_t kOffsetBuckets = 65536;
#else
        constexpr size_t kOffsetBuckets = 256;
#endif
        int off[kOffsetBuckets] = {};
        const auto off_groups = offset_alloc_size(_num_buckets);
        for (int i = 0; i < off_groups; i++)
            off[_offset[i]]++;

        size_t total = 0, sums = 0, sumo = 0;
        for (size_t i = 0; i < kOffsetBuckets; i++) {
            if (off[i] != EMPTY_OFFSET) {
                total += static_cast<size_t>(off[i]);
                sums += static_cast<size_t>(off[i]) * (i + 1);
                sumo += static_cast<size_t>(off[i]) * (i + 2);
                printf("\n%3d %8d %.3lf %.3lf", i, off[i], 1.0 * off[i] / off_groups, 100.0 * total / off_groups);
            }
        }
        printf(", 2o lf = %.3f average probe sequence length PSL = %.5lf:%.5lf\n", load_factor(), 1.0 * sums / total,
               0.5 * sumo / total);
    }

    // #define EMH_STATIS 10'000'000
    /// Make room for this many elements
    void rehash(uint64_t required_buckets) {
        if (required_buckets < _num_filled)
            return;

#if EMH_STATIS
        if (_num_filled > EMH_STATIS)
            dump_statics();
#endif

        uint64_t buckets = _num_filled > (1u << 16) ? (1u << 16) : simd_bytes;
        while (buckets < required_buckets) {
            buckets *= 2;
        }

        assert(buckets < max_size() && buckets > _num_filled);

        const auto pairs_size = (buckets + 1) * sizeof(PairT);

        const auto num_buckets = static_cast<size_t>(buckets);
        auto* new_data = reinterpret_cast<char*>(PairAllocTraits::allocate(_alloc, block_pair_elems(num_buckets)));
        auto old_states = _states;

        auto* new_pairs = reinterpret_cast<decltype(_pairs)>(new_data);
        _states = reinterpret_cast<decltype(_states)>(new_data + pairs_size);
        _offset = reinterpret_cast<decltype(_offset)>(_states + states_alloc_size(num_buckets));

        auto old_num_filled = _num_filled;
        auto old_pairs = _pairs;
        auto old_buckets = _num_buckets;

        _num_filled = 0;
        _num_buckets = num_buckets;
        _mask = num_buckets - 1;
        _pairs = new_pairs;

        // init empty
        std::fill_n(_states, num_buckets, State::EEMPTY);
        // set tail sentinel, covering 32B iterator loads on SSE builds
        std::fill_n(_states + num_buckets, state_tail_bytes(), State::ESENTINEL);
        // fill offset to 0
        std::fill_n(_offset, offset_alloc_size(num_buckets), EMPTY_OFFSET);

        {
            // Sentinel key/value are never accessed (only _states ESENTINEL
            // controls iteration), so no placement-new needed for non-trivial types.
            if constexpr (is_trivially_copyable())
                memset(reinterpret_cast<char*>(_pairs + num_buckets), 0, sizeof(PairT));
        }

        // Pipeline the reinsertion: hashing and target prefetches run 16
        // elements ahead of the stores, so the random access into the fresh
        // table (states + pairs, two distinct regions) overlaps with the
        // sequential backward walk over the old table. Same shape as the
        // emhash9 pipelined rehash.
        struct Stage {
            size_t src_bucket;
            size_t main_bucket;
            int8_t fp;
        };
        Stage ring[16];
        size_t produced = 0, consumed = 0, src = old_buckets;

        while (consumed < old_num_filled) {
            while (produced - consumed < 16 && src > 0) {
                --src;
                if (old_states[src] >= State::EFILLED) {
                    size_t main_bucket;
                    const auto key_h2 = hash_key2(main_bucket, old_pairs[src].first);
                    prefetch_heap_block(reinterpret_cast<char*>(&_pairs[main_bucket]));
                    prefetch_heap_block(reinterpret_cast<char*>(&_states[main_bucket]));
                    Stage& st = ring[produced++ & 15];
                    st.src_bucket = src;
                    st.main_bucket = main_bucket;
                    st.fp = key_h2;
                }
            }
            if (produced == consumed)
                break; // no filled entries remain

            const Stage& st = ring[consumed++ & 15];
            // Copy the pair into a register-resident local before any store:
            // states are byte arrays, whose stores may alias anything under
            // TBAA, so a heap reference would be reloaded around every store.
            PairT src_pair(std::move(old_pairs[st.src_bucket]));

            size_t bucket;
            {
                const auto vec = LOAD_UEPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[st.main_bucket]));
                const auto maske = static_cast<size_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, simd_empty)));
                bucket = maske ? st.main_bucket + CTZ(maske)
                               : find_empty_slot(st.main_bucket, st.main_bucket, 0, get_offset(st.main_bucket));
            }

            set_states(bucket, st.fp);
            emh_construct_noexcept([&] { new (_pairs + bucket) PairT(std::move(src_pair)); });
            _num_filled++;
            if constexpr (need_explicit_dtor())
                old_pairs[st.src_bucket].~PairT();
        }
        if (old_pairs != nullptr)
            PairAllocTraits::deallocate(_alloc, old_pairs, block_pair_elems(old_buckets));
    }

private:
    // raw-bucket fast erase (private: an int key argument would silently
    // convert to a bucket index and erase the wrong element)
    void _erase(size_t bucket) noexcept {
        _num_filled -= 1;
        if constexpr (need_explicit_dtor())
            _pairs[bucket].~PairT();

        // Always leave a tombstone. Reclaiming the slot as EEMPTY when bucket+1 is
        // empty is unsafe here: a key whose home group is this group may have been
        // displaced past it, and find() stops on the first EEMPTY it sees in the home
        // group, which would make that key unreachable (failed erase -> the table
        // keeps growing). This was observable as an IterateIntegers checksum failure
        // with EMH_PSL_LINEAR=1.
        _states[bucket] = State::EDELETE;

#if EMH_PSL_ERASE && EMH_PSL_LINEAR
        if (_states[bucket] == State::EEMPTY) {
            _offset[bucket] = EMPTY_OFFSET;
            bucket = (bucket - 1) & _mask;
            while (_states[bucket] == State::EDELETE) {
                _states[bucket] = State::EEMPTY;
                _offset[bucket] = EMPTY_OFFSET;
                bucket = (bucket - 1) & _mask;
            }
        }
#endif
    }

    static constexpr uint32_t state_tail_bytes() noexcept {
        return simd_bytes > EMH_ITERATOR_BITS ? static_cast<uint32_t>(simd_bytes)
                                              : static_cast<uint32_t>(EMH_ITERATOR_BITS);
    }

    static uint64_t states_alloc_size(uint64_t num_buckets) noexcept {
        return ((num_buckets + state_tail_bytes() + 63) / 64) * 64;
    }

    static uint64_t offset_alloc_size(uint64_t num_buckets) noexcept { return num_buckets / OFFSET_STEP + 1; }

    // The single mixed block layout is [pairs (buckets+1)][states (64B-rounded,
    // buckets + tail sentinel)][offsets (buckets/OFFSET_STEP+1)]. Pairs sit at
    // offset 0 so allocating the whole block as PairT elements keeps alignof(PairT)
    // for the pairs array; _states/_offset are byte arrays and need no alignment.
    // The element count is a pure function of num_buckets so deallocation
    // reproduces it exactly.
    static uint64_t block_pair_elems(uint64_t num_buckets) noexcept {
        const auto pairs_size = (num_buckets + 1) * sizeof(PairT);
        const auto total = pairs_size + states_alloc_size(num_buckets) * sizeof(_states[0]) +
                           offset_alloc_size(num_buckets) * sizeof(_offset[0]);
        return (total + sizeof(PairT) - 1) / sizeof(PairT);
    }

    // Can we fit another element?
    void check_expand_need() { reserve(_num_filled); }

    static void prefetch_heap_block(char* ctrl) {
        // Prefetch the heap-allocated memory region to resolve potential TLB
        // misses.  This is intended to overlap with execution of calculating the hash for a key.
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
        _mm_prefetch(reinterpret_cast<const char*>(ctrl), _MM_HINT_T0);
#elif defined(_MSC_VER)
        _mm_prefetch(reinterpret_cast<const char*>(ctrl));
#elif defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(static_cast<const void*>(ctrl));
#endif
    }

    inline uint32_t get_offset(size_t main_bucket) const noexcept {
#if defined(EMILIB2_OFFSET_STATS) && EMILIB2_OFFSET_STATS
        ++g_offset_stats.offset_calls;
#endif
#if EMH_SAFE_PSL == 2
        return _offset[main_bucket / OFFSET_STEP];
#elif EMH_SAFE_PSL
        const auto val = _offset[main_bucket / OFFSET_STEP];
        if (EMH_UNLIKELY(val > 128))
            return (val - 127) * 128;
        return val;
#else
        return _offset[main_bucket / OFFSET_STEP];
#endif
    }

    inline void set_offset(size_t main_bucket, uint32_t off) noexcept {
#if EMH_SAFE_PSL == 2
        _offset[main_bucket / OFFSET_STEP] = static_cast<OffsetType>(off);
#elif EMH_SAFE_PSL
        _offset[main_bucket / OFFSET_STEP] = off <= 128 ? off : 128 + off / 128;
#else
        _offset[main_bucket / OFFSET_STEP] = static_cast<uint8_t>(off);
#endif
    }

    // Called only for filled slots (fingerprint values in [EFILLED, ESENTINEL - 1]).
    inline void set_states(size_t ebucket, int8_t key_h2) noexcept { _states[ebucket] = key_h2; }

    inline size_t get_next_bucket(size_t next_bucket, size_t offset) const {
#if EMH_SAFE_PSL
        next_bucket += simd_bytes * offset | 1;
#elif EMH_PSL_LINEAR == 1
        next_bucket += offset < 8 ? simd_bytes * 2 + offset : (_num_buckets / 32) | 1;
#elif EMH_PSL_LINEAR == 2
        next_bucket += offset < 5 ? simd_bytes * offset : (_num_buckets / 11) | 1;
#else
        next_bucket += simd_bytes;
#endif
        return next_bucket & _mask;
    }

    // Find the main_bucket with this key, or return (size_t)-1
    template <typename K> EMH_INLINE size_t find_filled_bucket(const K& key) const noexcept {
#if defined(EMILIB2_OFFSET_STATS) && EMILIB2_OFFSET_STATS
        ++g_offset_stats.find_calls;
#endif
        size_t main_bucket;
        const auto key_h2 = hash_key2(main_bucket, key);

        const auto filled = SET1_EPI32(0x01010101u * static_cast<uint8_t>(key_h2));

        auto next_bucket = main_bucket;
        size_t offset = 0, max_offset = 0;

        {
            const auto vec = LOAD_UEPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[next_bucket]));
            auto maskf = static_cast<size_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, filled)));
            if (maskf) {
                prefetch_heap_block(reinterpret_cast<char*>(&_pairs[next_bucket]));
                do {
                    const auto fbucket = next_bucket + CTZ(maskf);
                    if (EMH_LIKELY(_eq(_pairs[fbucket].first, key)))
                        return fbucket;
                } while (maskf &= maskf - 1);
            }

            const auto maske = static_cast<size_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, simd_empty)));
            if (maske)
                return _num_buckets;
#if defined(EMILIB2_OFFSET_STATS) && EMILIB2_OFFSET_STATS
            ++g_offset_stats.find_offset_ops;
#endif
            max_offset = get_offset(main_bucket);
        }

        while (offset < max_offset) {
            next_bucket = get_next_bucket(next_bucket, ++offset);
            const auto vec = LOAD_UEPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[next_bucket]));
            auto maskf = static_cast<size_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, filled)));
            if (maskf) {
                prefetch_heap_block(reinterpret_cast<char*>(&_pairs[next_bucket]));
                do {
                    const auto fbucket = next_bucket + CTZ(maskf);
                    if (_eq(_pairs[fbucket].first, key))
                        return fbucket;
                } while (maskf &= maskf - 1);
            }
        }

        return _num_buckets;
    }

    // Find the main_bucket with this key, or return a good empty main_bucket to place the key in.
    // In the later case, the main_bucket is expected to be filled.
    template <typename K> EMILIB2_INSERT_INLINE size_t find_or_allocate(const K& key, bool& bnew) noexcept {
#if defined(EMILIB2_OFFSET_STATS) && EMILIB2_OFFSET_STATS
        ++g_offset_stats.allocate_calls;
        bool stat_offset_used = false;
#endif
        const auto required_buckets = static_cast<size_t>(static_cast<uint64_t>(_num_filled) * _mlf >> 28);
        if (EMH_UNLIKELY(required_buckets >= _num_buckets))
            rehash(required_buckets + 2);

        size_t main_bucket;
        const auto key_h2 = hash_key2(main_bucket, key);
        prefetch_heap_block(reinterpret_cast<char*>(&_pairs[main_bucket]));
        const auto filled = SET1_EPI32(0x01010101u * static_cast<uint8_t>(key_h2));
        auto next_bucket = main_bucket, offset = 0u;
        uint32_t max_offset = 0;
        constexpr size_t chole = static_cast<size_t>(-1);
        size_t hole = chole;

        do {
            const auto vec = LOAD_UEPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[next_bucket]));
            auto maskf = static_cast<size_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, filled)));

            // 1. find filled
            while (maskf) {
                const auto fbucket = next_bucket + CTZ(maskf);
                if (_eq(_pairs[fbucket].first, key)) {
                    bnew = false;
                    return fbucket;
                }
                maskf &= maskf - 1;
            }

            if (hole == chole) {
                // 2. find empty
                const auto maske = static_cast<size_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, simd_empty)));
                if (maske) {
                    const auto ebucket = next_bucket + CTZ(maske);
                    set_states(ebucket, key_h2);
                    return ebucket;
                }
                const auto maskd = static_cast<size_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, simd_delete)));
                if (maskd)
                    hole = next_bucket + CTZ(maskd);
            }

            // 4. next round
            next_bucket = get_next_bucket(next_bucket, ++offset);
            if (offset == 1)
                max_offset = get_offset(main_bucket);
#if defined(EMILIB2_OFFSET_STATS) && EMILIB2_OFFSET_STATS
            if (!stat_offset_used) {
                stat_offset_used = true;
                ++g_offset_stats.allocate_offset_ops;
            }
#endif
        } while (offset <= max_offset);

        if (hole != chole) {
            set_states(hole, key_h2);
            return hole;
        }

        const auto ebucket = find_empty_slot(main_bucket, next_bucket, offset, max_offset);
        set_states(ebucket, key_h2);
        return ebucket;
    }

    inline size_t empty_delete(size_t next_bucket) const noexcept {
#if 0 // EMH_ITERATOR_BITS == 32
        const auto vec = _mm256_loadu_si256((__m256i const *)&_states[next_bucket]);
        return _mm256_movemask_epi8(_mm256_cmpgt_epi8(simd2_filled, vec));
#else
        const auto vec = LOAD_UEPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[next_bucket]));
        return static_cast<size_t>(MOVEMASK_EPI8(CMPGT_EPI8(simd_sentinel, vec)));
#endif
    }

    inline size_t filled_mask(size_t next_bucket) const noexcept {
#if EMH_ITERATOR_BITS == 32
        const auto vec = _mm256_loadu_si256((__m256i const*)&_states[next_bucket]);
        return static_cast<size_t>(_mm256_movemask_epi8(_mm256_cmpgt_epi8(vec, simd2_delete)));
#else
        const auto vec = LOAD_UEPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[next_bucket]));
        return static_cast<size_t>(MOVEMASK_EPI8(CMPGT_EPI8(vec, simd_delete)));
#endif
    }

    size_t find_empty_slot(size_t main_bucket, size_t next_bucket, size_t offset, uint32_t max_offset) noexcept {
        for (;;) {
            const auto maske = empty_delete(next_bucket);
            if (maske) {
                const auto ebucket = CTZ(maske) + next_bucket;
                prefetch_heap_block(reinterpret_cast<char*>(&_pairs[ebucket]));
                set_offset(main_bucket, offset > max_offset ? offset : max_offset);
                return ebucket;
            }
            next_bucket = get_next_bucket(next_bucket, ++offset);
        }
    }

    size_t find_first_slot(size_t next_bucket) const noexcept {
        if (_num_filled == 0)
            return _num_buckets;
        while (next_bucket < _num_buckets) {
            const auto maske = filled_mask(next_bucket);
            if (maske) {
                const auto bucket = next_bucket + CTZ(maske);
                return bucket < _num_buckets ? bucket : _num_buckets;
            }
            next_bucket += EMH_ITERATOR_BITS;
        }
        return _num_buckets;
    }

private:
    EMH_NO_UNIQUE_ADDRESS HashT _hasher;
    EMH_NO_UNIQUE_ADDRESS EqT _eq;
    EMH_NO_UNIQUE_ADDRESS PairAlloc _alloc;
    int8_t* _states = nullptr;
    OffsetType* _offset = nullptr;
    PairT* _pairs = nullptr;
    size_t _num_buckets = 0;
    size_t _mask = 0;
    size_t _num_filled = 0;
    uint32_t _mlf = static_cast<uint32_t>((1 << 28) / EMH_DEFAULT_LOAD_FACTOR);
};

} // namespace emilib2
#undef LOAD_UEPI8
