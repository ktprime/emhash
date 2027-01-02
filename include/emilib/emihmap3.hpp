// LICENSE:
// File revision: 1.2.0 (not the emhash library release version; see VERSION)
// https://github.com/ktprime/emhash/blob/master/include/emilib/emihmap3.hpp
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

// Main emihmap3 implementation with sandwich layout: states are contiguous at
// the front of a single allocation, followed by pairs. This combines the fast
// FindMiss of the original split-layout (contiguous states → SIMD scans hit no
// pair data) with the single-malloc/single-free advantage of the flat layout.

#pragma once

#include "config.h"

namespace emilib3 {

#ifndef EMILIB3_STATE_DEFINED
enum State : int8_t {
    EEMPTY = -128,
    EDELETE = EEMPTY + 1,
    EFILLED = EDELETE + 1,
    SENTINEL = 127,
    GROUP_INDEX = 15, //> 0
};
#define EMILIB3_STATE_DEFINED
#endif

#ifndef EMILIB3_LOAD_FACTOR_DEFINED
#ifndef EMH_DEFAULT_LOAD_FACTOR
constexpr static float EMH_DEFAULT_LOAD_FACTOR = 0.84f;
#endif
constexpr static float EMH_MAX_LOAD_FACTOR = 0.999f;
constexpr static float EMH_MIN_LOAD_FACTOR = 0.25f;
#define EMILIB3_LOAD_FACTOR_DEFINED
#endif

#ifndef EMILIB3_SIMD_DEFINED
#define EMILIB3_SIMD_DEFINED
#ifndef AVX2_EHASH
const static auto simd_empty = _mm_set1_epi8(EEMPTY);
const static auto simd_delete = _mm_set1_epi8(EDELETE);
const static auto simd_filled = _mm_set1_epi8(EFILLED);
#elif defined(AVX2_EHASH)
const static auto simd_empty = _mm256_set1_epi8(EEMPTY);
const static auto simd_delete = _mm256_set1_epi8(EDELETE);
const static auto simd_filled = _mm256_set1_epi8(EFILLED);
#elif defined(AVX512_EHASH)
const static auto simd_empty = _mm512_set1_epi8(EEMPTY);
const static auto simd_delete = _mm512_set1_epi8(EDELETE);
const static auto simd_filled = _mm512_set1_epi8(EFILLED);
#endif

// find filled or empty
constexpr static uint8_t simd_bytes = sizeof(simd_empty) / sizeof(uint8_t);
#endif

// Map and set use distinct macro names for their aligned/unaligned loads, but
// the macro definitions themselves must be shared: whichever header is
// included first creates the SIMD constants above.
#ifndef EM3_SET1_EPI8
#ifndef AVX2_EHASH
#define EM3_SET1_EPI8 _mm_set1_epi8
#define EM3_SET1_EPI32 _mm_set1_epi32
#define EM3_LOAD_EPI8 _mm_load_si128
#define EM3_MOVEMASK_EPI8 _mm_movemask_epi8
#define EM3_CMPEQ_EPI8 _mm_cmpeq_epi8
#define EM3_CMPGT_EPI8 _mm_cmpgt_epi8
#elif defined(AVX2_EHASH)
#define EM3_SET1_EPI8 _mm256_set1_epi8
#define EM3_SET1_EPI32 _mm256_set1_epi32
#define EM3_LOAD_EPI8 _mm256_load_si256
#define EM3_MOVEMASK_EPI8 _mm256_movemask_epi8
#define EM3_CMPEQ_EPI8 _mm256_cmpeq_epi8
#define EM3_CMPGT_EPI8 _mm256_cmpgt_epi8
#elif defined(AVX512_EHASH)
#define EM3_SET1_EPI8 _mm512_set1_epi8
#define EM3_LOAD_EPI8 _mm512_load_si512
#define EM3_MOVEMASK_EPI8 _mm512_movemask_epi8
#define EM3_CMPEQ_EPI8 _mm512_test_epi8_mask
#define EM3_CMPGT_EPI8 _mm512_cmpgt_epi8
#endif
#endif

#ifndef SET1_EPI8
#ifndef AVX2_EHASH
#define SET1_EPI8 _mm_set1_epi8
#define SET1_EPI32 _mm_set1_epi32
#define LOAD_EPI8 _mm_loadu_si128
#define MOVEMASK_EPI8 _mm_movemask_epi8
#define CMPEQ_EPI8 _mm_cmpeq_epi8
#define CMPGT_EPI8 _mm_cmpgt_epi8
#elif defined(AVX2_EHASH)
#define SET1_EPI8 _mm256_set1_epi8
#define LOAD_EPI8 _mm256_loadu_si256
#define MOVEMASK_EPI8 _mm256_movemask_epi8
#define CMPEQ_EPI8 _mm256_cmpeq_epi8
#define CMPGT_EPI8 _mm256_cmpgt_epi8
#elif defined(AVX512_EHASH)
#define SET1_EPI8 _mm512_set1_epi8
#define LOAD_EPI8 _mm512_loadu_si512
#define MOVEMASK_EPI8 _mm512_movemask_epi8
#define CMPEQ_EPI8 _mm512_test_epi8_mask
#endif
#endif

/// A cache-friendly hash table with open addressing, linear probing and power-of-two capacity
/// Sandwich layout: contiguous states at the front, pairs after, in a single malloc.
template <typename KeyT, typename ValueT, typename HashT = std::hash<KeyT>, typename EqT = std::equal_to<KeyT>,
          typename AllocT = std::allocator<std::pair<KeyT, ValueT>>>
class HashMap {
private:
    using htype = HashMap<KeyT, ValueT, HashT, EqT, AllocT>;

    using PairT = std::pair<const KeyT, ValueT>;
    // The block hosts SIMD-aligned state bytes at offset 0, so it must be allocated through an
    // explicitly over-aligned rebound type — the same alignment contract malloc provided before
    // allocator support. std::max_align_t cannot be used here: it is only 8B-aligned on
    // MSVC/x64 (long double == double), which made _mm_load_si128 fault on misaligned states.
    // alignas(64) covers every simd_bytes variant (SSE2 16B / AVX2 32B / AVX512 64B);
    // sizeof == alignment so the element count reproduces the block size exactly.
    struct alignas(64) AlignedBlock {};
    using RawAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<AlignedBlock>;
    using RawAllocTraits = std::allocator_traits<RawAlloc>;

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
            // Integral keys: fingerprint from the raw key with one Fibonacci multiply so
            // dense key ranges keep 253 distinct fingerprints independent of the hasher.
            const auto key_mixed = static_cast<uint64_t>(key) * UINT64_C(0x9E3779B97F4A7C15);
            const auto h8 = static_cast<int>(key_mixed >> 56);
            return static_cast<int8_t>(h8 - 3 * (h8 >= 253) + static_cast<int>(EFILLED));
        }
    }

    // Non-integral keys: the hash is already well mixed (std::hash<std::string> is a
    // murmur/FNV mix), so map it straight into [EFILLED, EFILLED + 252] with one modulo.
    // 253 is coprime with the power-of-two bucket count, so the fingerprint stays
    // independent of the home group, and the range never touches EEMPTY/EDELETE/sentinel.
    template <typename HashType> static EMH_INLINE int8_t fp_from_hash(HashType key_hash) noexcept {
        const auto h8 = static_cast<uint64_t>(key_hash) % 253;
        return static_cast<int8_t>(static_cast<int>(h8) + static_cast<int>(EFILLED));
    }

    // Access helpers: direct array access into contiguous states/pairs
    EMH_INLINE int8_t& state_at(size_t bucket) noexcept { return _states[bucket]; }
    EMH_INLINE const int8_t& state_at(size_t bucket) const noexcept { return _states[bucket]; }
    EMH_INLINE PairT& pair_at(size_t bucket) noexcept { return _pairs[bucket]; }
    EMH_INLINE const PairT& pair_at(size_t bucket) const noexcept { return _pairs[bucket]; }

    class const_iterator;
    class iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = PairT;
        using pointer = value_type*;
        using reference = value_type&;

        iterator() {}
        iterator(htype* hash_map, size_t bucket) : _map(hash_map), _bucket(bucket) {
            _bmask = _from = static_cast<size_t>(-1);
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
        pointer operator->() const { return &_map->_pairs[_bucket]; }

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
                _bmask = _map->filled_mask(_from += simd_bytes);
            } while (_bmask == 0);

            _bucket = _from + CTZ(_bmask);
        }

    public:
        htype* _map;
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

        reference operator*() const { return _map->pair_at(_bucket); }
        pointer operator->() const { return &_map->pair_at(_bucket); }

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
          _alloc(RawAllocTraits::select_on_container_copy_construction(other._alloc)) {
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
            if constexpr (RawAllocTraits::propagate_on_container_copy_assignment::value) {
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
                // Release the old block BEFORE zeroing _num_buckets: the deallocation element
                // count is derived from it, so it must still hold the old capacity here.
                release_buffers();
                _num_filled = 0;
                rehash(other._num_buckets);
            }
#if defined(EMH_MAP3_SPLIT_ALLOC)
            memcpy(_buffer, other._buffer, states_alloc_size(_num_buckets));
            memcpy(_pairs_buffer, other._pairs_buffer, pairs_alloc_size(_num_buckets));
#else
            // Copy the entire buffer: states + sentinel + pairs + sentinel pair
            const auto sz = buffer_size();
            memcpy(_buffer, other._buffer, sz);
#endif
            _num_filled = other._num_filled;
            _max_probe_length = other._max_probe_length;
            _mlf = other._mlf;
            return;
        }

        clear();

        if (other._num_buckets != _num_buckets) {
            // Release the old block BEFORE zeroing _num_buckets: the deallocation element
            // count is derived from it, so it must still hold the old capacity here.
            release_buffers();
            _num_filled = 0;
            rehash(other._num_buckets);
        }

        // Copy live pairs one by one and publish each state after its pair is constructed.
        for (auto it = other.cbegin(); it.bucket() != _num_buckets; ++it) {
            const auto bucket = it.bucket();
            emh_construct_noexcept([&] { new (&pair_at(bucket)) PairT(*it); });
            _states[bucket] = other._states[bucket];
            ++_num_filled;
        }
        _num_filled = other._num_filled;
        // Copy states section (including sentinel)
        memcpy(_states, other._states, _num_buckets + simd_bytes);

        _max_probe_length = other._max_probe_length;
        _mlf = other._mlf;
    }

    void swap(HashMap& other) noexcept {
        std::swap(_hasher, other._hasher);
        std::swap(_eq, other._eq);
        std::swap(_alloc, other._alloc);
        std::swap(_buffer, other._buffer);
#if defined(EMH_MAP3_SPLIT_ALLOC)
        std::swap(_pairs_buffer, other._pairs_buffer);
#endif
        std::swap(_states, other._states);
        std::swap(_pairs, other._pairs);
        std::swap(_num_buckets, other._num_buckets);
        std::swap(_num_filled, other._num_filled);
        std::swap(_max_probe_length, other._max_probe_length);
        std::swap(_mask, other._mask);
        std::swap(_mlf, other._mlf);
    }

    // -------------------------------------------------------------

    iterator begin() noexcept { return {this, find_filled_slot(0)}; }

    const_iterator cbegin() const noexcept { return {this, find_filled_slot(0)}; }

    const_iterator begin() const noexcept { return cbegin(); }

    iterator end() noexcept { return {this, _num_buckets}; }

    const_iterator cend() const noexcept { return {this, _num_buckets}; }

    const_iterator end() const noexcept { return cend(); }

    size_t size() const noexcept { return _num_filled; }

    bool empty() const noexcept { return _num_filled == 0; }

    // Returns the number of buckets.
    size_t bucket_count() const noexcept { return _num_buckets; }

    /// Returns average number of elements per bucket.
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
        return pair_at(bucket).second;
    }

    template <typename K = KeyT> const ValueT& at(const K& key) const {
        const auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            EMH_CRASH();
        return pair_at(bucket).second;
    }

#ifndef EMH_NO_NONSTD_API
    template <typename K = KeyT> ValueT* try_get(const K& key) noexcept {
        auto bucket = find_filled_bucket(key);
        return bucket == _num_buckets ? nullptr : &pair_at(bucket).second;
    }

    template <typename K = KeyT> const ValueT* try_get(const K& key) const noexcept {
        auto bucket = find_filled_bucket(key);
        return bucket == _num_buckets ? nullptr : &pair_at(bucket).second;
    }

    /// set value if key exists
    template <typename K = KeyT>
    bool try_set(const K& key, const ValueT& val) noexcept(std::is_nothrow_copy_assignable<ValueT>::value) {
        const auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            return false;
        pair_at(bucket).second = val;
        return true;
    }

    /// set value if key exists (move)
    template <typename K = KeyT>
    bool try_set(const K& key, ValueT&& val) noexcept(std::is_nothrow_move_assignable<ValueT>::value) {
        const auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            return false;
        pair_at(bucket).second = std::move(val);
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

    /// Returns a pair consisting of an iterator to the inserted element
    /// (or to the element that prevented the insertion)
    /// and a bool denoting whether the insertion took place.
    template <typename K, typename V> EMH_INLINE std::pair<iterator, bool> do_insert(K&& key, V&& val) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);

        if (bempty) {
            emh_construct_noexcept([&] { new (&pair_at(bucket)) PairT(std::forward<K>(key), std::forward<V>(val)); });
            _num_filled++;
        }
        return {{this, bucket}, bempty};
    }

    std::pair<iterator, bool> do_insert(const value_type& value) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(value.first, bempty);
        if (bempty) {
            emh_construct_noexcept([&] { new (&pair_at(bucket)) PairT(value); });
            _num_filled++;
        }
        return {{this, bucket}, bempty};
    }

    std::pair<iterator, bool> do_insert(value_type&& value) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(value.first, bempty);
        if (bempty) {
            emh_construct_noexcept([&] { new (&pair_at(bucket)) PairT(std::move(value)); });
            _num_filled++;
        }
        return {{this, bucket}, bempty};
    }

    template <class... Args> EMH_INLINE std::pair<iterator, bool> emplace(Args&&... args) {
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

    std::pair<iterator, bool> insert(value_type&& value) noexcept { return do_insert(std::move(value)); }

    std::pair<iterator, bool> insert(const value_type& value) noexcept { return do_insert(value); }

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
            const size_t required_buckets = static_cast<size_t>(static_cast<uint64_t>(_num_filled) * _mlf >> 28);
            if (required_buckets >= _num_buckets)
                rehash(required_buckets + 2);
        }

        size_t main_bucket;
        const auto key_h2 = hash_key2(main_bucket, key);
        prefetch_write(reinterpret_cast<char*>(&pair_at(main_bucket)));
        const auto bucket = find_empty_slot(main_bucket, 0);

        set_states(bucket, key_h2);
        emh_construct_noexcept([&] { new (&pair_at(bucket)) PairT(std::forward<K>(key), std::forward<V>(val)); });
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

        // Check if inserting a new val rather than overwriting an old entry
        if (bempty) {
            emh_construct_noexcept([&] { new (&pair_at(bucket)) PairT(std::forward<K>(key), std::forward<V>(val)); });
            _num_filled++;
        } else {
            pair_at(bucket).second = std::forward<V>(val);
        }

        return {{this, bucket}, bempty};
    }

#ifndef EMH_NO_NONSTD_API
    bool set_get(const KeyT& key, const ValueT& val, ValueT& oldv) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        /* Check if inserting a new value rather than overwriting an old entry */
        if (bempty) {
            emh_construct_noexcept([&] { new (&pair_at(bucket)) PairT(key, val); });
            _num_filled++;
        } else {
            oldv = pair_at(bucket).second;
        }
        return bempty;
    }
#endif

    EMH_INLINE ValueT& operator[](const KeyT& key) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        /* Check if inserting a new value rather than overwriting an old entry */
        if (bempty) {
            emh_construct_noexcept([&] { new (&pair_at(bucket)) PairT(key, std::move(ValueT())); });
            _num_filled++;
        }

        return pair_at(bucket).second;
    }

    ValueT& operator[](KeyT&& key) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);
        if (bempty) {
            emh_construct_noexcept([&] { new (&pair_at(bucket)) PairT(std::move(key), std::move(ValueT())); });
            _num_filled++;
        }

        return pair_at(bucket).second;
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
#if __cplusplus >= 201402L || _MSC_VER > 1600
        return !(std::is_trivially_destructible<KeyT>::value && std::is_trivially_destructible<ValueT>::value);
#else
        return !(std::is_trivially_destructible<KeyT>::value && std::is_trivially_destructible<ValueT>::value);
#endif
    }

    static constexpr bool is_trivially_copyable() {
#if __cplusplus >= 201402L || _MSC_VER > 1600
        return (std::is_trivially_copyable<KeyT>::value && std::is_trivially_copyable<ValueT>::value);
#else
        return (std::is_trivially_copyable<KeyT>::value && std::is_trivially_copyable<ValueT>::value);
#endif
    }

    void clear_meta() noexcept {
        memset(_states, State::EEMPTY, _num_buckets);
        memset(_states + _num_buckets, State::SENTINEL, simd_bytes);
        _num_filled = 0;
        _max_probe_length = 0;
    }

    void clear_data() noexcept {
        if (need_explicit_dtor() && _num_filled) {
            for (auto it = begin(); _num_filled; ++it) {
                const auto bucket = it.bucket();
                pair_at(bucket).~PairT();
                _num_filled -= 1;
            }
        }
    }

    void release_buffers() noexcept {
        if (_buffer != nullptr) {
            release_blocks(_buffer, split_pairs(), _num_buckets);
            _buffer = nullptr;
        }
#if defined(EMH_MAP3_SPLIT_ALLOC)
        _pairs_buffer = nullptr;
#endif
        _states = nullptr;
        _pairs = nullptr;
        _num_buckets = _mask = 0;
    }

    /// Remove all elements, keeping full capacity.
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
        printf("\n3ss load_factor = %.3f max_probe_length = %llu buckets = %llu filled = %llu\n", load_factor(),
               static_cast<unsigned long long>(_max_probe_length), static_cast<unsigned long long>(_num_buckets),
               static_cast<unsigned long long>(_num_filled));
    }

    /// Make room for this many elements
    void rehash(uint64_t required_buckets) {
        if (required_buckets < _num_filled)
            return;

        uint64_t buckets = _num_filled > (1u << 16) ? (1u << 16) : simd_bytes;
        while (buckets < required_buckets) {
            buckets *= 2;
        }

        assert(buckets <= max_size() && buckets > _num_filled);

        const auto num_buckets = static_cast<size_t>(buckets);

#if defined(EMH_MAP3_SPLIT_ALLOC)
        // Split-allocation variant (measurement switch): states and pairs come from two
        // independent 64B-aligned blocks instead of one sandwich block.
        auto* new_states_base =
            reinterpret_cast<char*>(RawAllocTraits::allocate(_alloc, states_block_elems(num_buckets)));
        auto* new_pairs_base =
            reinterpret_cast<char*>(RawAllocTraits::allocate(_alloc, pairs_block_elems(num_buckets)));
        auto* new_states = reinterpret_cast<int8_t*>(new_states_base);
        auto* new_pairs = reinterpret_cast<PairT*>(new_pairs_base);
#else
        // States: num_buckets bytes + simd_bytes sentinel bytes, rounded up to 64B boundary
        auto* new_buffer = reinterpret_cast<char*>(RawAllocTraits::allocate(_alloc, block_pair_elems(num_buckets)));
        auto* new_states = reinterpret_cast<int8_t*>(new_buffer);
        auto* new_pairs = reinterpret_cast<PairT*>(new_buffer + states_alloc_size(num_buckets));
#endif

        auto old_num_filled = _num_filled;
        auto old_buffer = _buffer;
#if defined(EMH_MAP3_SPLIT_ALLOC)
        auto old_pairs_buffer = _pairs_buffer;
#endif
        auto old_states = _states;
        auto old_pairs = _pairs;
        auto old_num_buckets = _num_buckets;
#if EMH_STATIS
        auto max_probe_length = _max_probe_length;
#endif

        _num_filled = 0;
        _num_buckets = num_buckets;
        _mask = num_buckets - 1;
#if defined(EMH_MAP3_SPLIT_ALLOC)
        _buffer = new_states_base;
        _pairs_buffer = new_pairs_base;
#else
        _buffer = new_buffer;
#endif
        _states = new_states;
        _pairs = new_pairs;

        // Initialize states to EEMPTY and set sentinel group
        memset(_states, State::EEMPTY, num_buckets);
        memset(_states + num_buckets, State::SENTINEL, simd_bytes);

        // Zero-initialize sentinel pair for trivially copyable types
        if constexpr (is_trivially_copyable())
            memset(reinterpret_cast<char*>(&_pairs[num_buckets]), 0, sizeof(PairT));

#if EMH_STATIS
        auto collision = 0;
#endif

        for (size_t src_bucket = old_num_buckets - 1; _num_filled < old_num_filled; --src_bucket) {
            if (old_states && old_states[src_bucket] >= State::EFILLED) {
                auto& src_pair = old_pairs[src_bucket];
                size_t main_bucket;
                const auto key_h2 = hash_key2(main_bucket, src_pair.first);
                const auto bucket = find_empty_slot(main_bucket, 0);

                set_states(bucket, key_h2);
                emh_construct_noexcept([&] { new (&pair_at(bucket)) PairT(std::move(src_pair)); });
                _num_filled++;
                if constexpr (need_explicit_dtor())
                    src_pair.~PairT();
            }
        }

#if EMH_STATIS
        if (_num_filled > 1000000)
            printf("\t\t\tmax_probe_length/_max_probe_length = %d/%d, collsions = %d, collision = %.2f%%\n",
                   max_probe_length, _max_probe_length, collision, collision * 100.0f / _num_buckets);
#endif

#if defined(EMH_MAP3_SPLIT_ALLOC)
        release_blocks(old_buffer, old_pairs_buffer, old_num_buckets);
#else
        release_blocks(old_buffer, nullptr, old_num_buckets);
#endif
    }

private:
    // raw-bucket fast erase (private: an int key argument would silently
    // convert to a bucket index and erase the wrong element)
    void _erase(size_t bucket) noexcept {
        _num_filled -= 1;
        if constexpr (need_explicit_dtor())
            pair_at(bucket).~PairT();
#if 1
        const auto gbucket = bucket / simd_bytes * simd_bytes;
        state_at(bucket) = group_mask(gbucket) == State::EEMPTY ? State::EEMPTY : State::EDELETE;
#else
        state_at(bucket) = State::EDELETE;
        if (EMH_UNLIKELY(_num_filled == 0))
            clear_meta();
#endif
    }

    // The single mixed block layout is [states (64B-rounded)][pairs (buckets+1)]. The whole block
    // is allocated as 64B-aligned AlignedBlock elements through the rebound allocator so the SIMD
    // state bytes at offset 0 keep their alignment regardless of the user allocator. The element
    // count is a pure function of num_buckets so deallocation reproduces it exactly.
    static uint64_t block_pair_elems(uint64_t num_buckets) noexcept {
        const auto total = states_alloc_size(num_buckets) + pairs_alloc_size(num_buckets);
        return (total + sizeof(AlignedBlock) - 1) / sizeof(AlignedBlock);
    }

    // Bytes reserved for the state array (including the SIMD sentinel group), 64B-rounded.
    static uint64_t states_alloc_size(uint64_t num_buckets) noexcept {
        return ((num_buckets + simd_bytes + 63) / 64) * 64;
    }

    // Bytes reserved for the pair array (buckets + one sentinel pair).
    static uint64_t pairs_alloc_size(uint64_t num_buckets) noexcept { return (num_buckets + 1) * sizeof(PairT); }

#if defined(EMH_MAP3_SPLIT_ALLOC)
    static uint64_t states_block_elems(uint64_t num_buckets) noexcept {
        return states_alloc_size(num_buckets) / sizeof(AlignedBlock);
    }

    static uint64_t pairs_block_elems(uint64_t num_buckets) noexcept {
        return (pairs_alloc_size(num_buckets) + sizeof(AlignedBlock) - 1) / sizeof(AlignedBlock);
    }

    char* split_pairs() const noexcept { return _pairs_buffer; }
#else
    static char* split_pairs() noexcept { return nullptr; }
#endif

    // Free the blocks that currently hold a table of `num_buckets` buckets.
    void release_blocks(char* states_buf, char* pairs_buf, uint64_t num_buckets) noexcept {
        if (states_buf == nullptr)
            return;
#if defined(EMH_MAP3_SPLIT_ALLOC)
        RawAllocTraits::deallocate(_alloc, reinterpret_cast<AlignedBlock*>(states_buf),
                                   states_block_elems(num_buckets));
        if (pairs_buf != nullptr)
            RawAllocTraits::deallocate(_alloc, reinterpret_cast<AlignedBlock*>(pairs_buf),
                                       pairs_block_elems(num_buckets));
#else
        (void)pairs_buf;
        RawAllocTraits::deallocate(_alloc, reinterpret_cast<AlignedBlock*>(states_buf), block_pair_elems(num_buckets));
#endif
    }

private:
    // Compute total buffer size for the current _num_buckets (used by clone)
    size_t buffer_size() const {
        const auto states_alloc = ((static_cast<size_t>(_num_buckets) + simd_bytes + 63) / 64) * 64;
        const auto pairs_size = (static_cast<size_t>(_num_buckets) + 1) * sizeof(PairT);
        return static_cast<size_t>(states_alloc + pairs_size);
    }

    // Can we fit another element?
    void check_expand_need() { reserve(_num_filled); }

    // Prefetch for read operations (find). The find site issues this right after a
    // fingerprint hit, so the pair load overlaps the equality checks.
    // config.hpp disables read prefetch globally (EMH_NO_READ_PREFETCH), but on this
    // sandwich layout the find-site prefetch measured 7-12% faster hit/erase at
    // n=200k..220k, so it stays enabled; define EMILIB3_NO_FIND_PREFETCH to opt out.
    static void prefetch_read(char* ctrl) {
#if !defined(EMILIB3_NO_FIND_PREFETCH) && (defined(_MSC_VER) || defined(__GNUC__) || defined(__clang__))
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
    static void prefetch_write(char* ctrl) {
#if !defined(EMH_NO_WRITE_PREFETCH) && (defined(_MSC_VER) || defined(__GNUC__) || defined(__clang__))
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
        _mm_prefetch(reinterpret_cast<const char*>(ctrl), _MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(static_cast<const void*>(ctrl), 1, 1);
#endif
#else
        (void)ctrl;
#endif
    }

    inline int8_t group_mask(size_t gbucket) const noexcept { return state_at(gbucket + simd_bytes - 1); }

    void set_states(size_t ebucket, int8_t key_h2) noexcept { state_at(ebucket) = key_h2; }

    inline void set_offset(size_t offset) noexcept { _max_probe_length = offset; }

    inline size_t get_next_bucket(size_t next_bucket, size_t offset) const noexcept {
        // return (next_bucket + simd_bytes) & _mask;
        if (offset < 7) // || _num_buckets < 32 * simd_bytes)
            next_bucket += simd_bytes * offset;
        else
            next_bucket += ((_num_buckets / 8 / simd_bytes) | 1) * simd_bytes;
        return next_bucket & _mask;
    }

    // Find the bucket with this key, or return (size_t)-1
    template <typename K> EMH_INLINE size_t find_filled_bucket(const K& key) const noexcept {
        size_t main_bucket;
        size_t offset = 0;
        const auto key_h2 = hash_key2(main_bucket, key);
        const auto filled = EM3_SET1_EPI8(key_h2);
        auto next_bucket = main_bucket;
        const auto max_probe = _max_probe_length;

        do {
            const auto vec = EM3_LOAD_EPI8(reinterpret_cast<const decltype(&simd_empty)>(&_states[next_bucket]));
            auto maskf = static_cast<size_t>(EM3_MOVEMASK_EPI8(EM3_CMPEQ_EPI8(vec, filled)));
            if (maskf) {
                prefetch_read(reinterpret_cast<char*>(&_pairs[next_bucket]));
                do {
                    const auto slot = CTZ(maskf);
                    const auto fbucket = next_bucket + slot;
                    if (EMH_LIKELY(_eq(_pairs[fbucket].first, key)))
                        return fbucket;
                } while (maskf &= maskf - 1);
            }

            const auto maske = static_cast<size_t>(EM3_MOVEMASK_EPI8(EM3_CMPEQ_EPI8(vec, simd_empty)));
            if (maske)
                return _num_buckets;
            if (offset >= max_probe)
                return _num_buckets;
            next_bucket = get_next_bucket(next_bucket, ++offset);
        } while (true);
    }

    // Find the bucket with this key, or return a good empty bucket to place the key in.
    // In the later case, the bucket is expected to be filled.
    template <typename K> EMH_INLINE size_t find_or_allocate(const K& key, bool& bnew) noexcept {
        const size_t required_buckets = static_cast<size_t>(static_cast<uint64_t>(_num_filled) * _mlf >> 28);
        if (EMH_UNLIKELY(required_buckets >= _num_buckets))
            rehash(required_buckets + 2);

        size_t main_bucket;
        const auto key_h2 = hash_key2(main_bucket, key);
        prefetch_write(reinterpret_cast<char*>(&pair_at(main_bucket)));
        const auto filled = EM3_SET1_EPI32(0x01010101u * static_cast<uint8_t>(key_h2));
        auto next_bucket = main_bucket;
        size_t offset = 0u;
        const auto max_probe = _max_probe_length;
        constexpr size_t chole = static_cast<size_t>(-1);
        size_t hole = chole;

        do {
            const auto vec = EM3_LOAD_EPI8(reinterpret_cast<const decltype(&simd_empty)>(&_states[next_bucket]));
            auto maskf = static_cast<size_t>(EM3_MOVEMASK_EPI8(EM3_CMPEQ_EPI8(vec, filled)));
            // 1. find filled
            while (maskf != 0) {
                const auto slot = CTZ(maskf);
                const auto fbucket = next_bucket + slot;
                if (_eq(_pairs[fbucket].first, key)) {
                    bnew = false;
                    return fbucket;
                }
                maskf &= maskf - 1;
            }

            if (hole == chole) {
                // 2. find the first empty-or-deleted slot
                const auto maskhole = static_cast<size_t>(EM3_MOVEMASK_EPI8(EM3_CMPGT_EPI8(simd_filled, vec)));
                const auto maske = static_cast<size_t>(EM3_MOVEMASK_EPI8(EM3_CMPEQ_EPI8(vec, simd_empty)));
                if (maske) {
                    const auto hbucket = next_bucket + CTZ(maskhole);
                    set_states(hbucket, key_h2);
                    return hbucket;
                }
                if (maskhole)
                    hole = next_bucket + CTZ(maskhole);
            }

            // 4. next round
            if (offset >= max_probe)
                break;
            next_bucket = get_next_bucket(next_bucket, ++offset);

        } while (true);

        if (hole != chole) {
            set_states(hole, key_h2);
            return hole;
        }

        const auto ebucket = find_empty_slot(next_bucket, offset);
        set_states(ebucket, key_h2);

        return ebucket;
    }

    inline size_t empty_delete(size_t gbucket) const noexcept {
        const auto vec = EM3_LOAD_EPI8(reinterpret_cast<const decltype(&simd_empty)>(&_states[gbucket]));
        return static_cast<size_t>(EM3_MOVEMASK_EPI8(EM3_CMPGT_EPI8(simd_filled, vec)));
    }

    inline size_t filled_mask(size_t gbucket) const noexcept {
        const auto vec = EM3_LOAD_EPI8(reinterpret_cast<const decltype(&simd_empty)>(&_states[gbucket]));
        return static_cast<size_t>(EM3_MOVEMASK_EPI8(EM3_CMPGT_EPI8(vec, simd_delete)));
    }

    size_t find_empty_slot(size_t next_bucket, size_t offset) noexcept {
        for (;;) {
            const auto maske = empty_delete(next_bucket);
            if (maske) {
                const auto slot = CTZ(maske);
                const auto ebucket = next_bucket + slot;
                prefetch_write(reinterpret_cast<char*>(&pair_at(ebucket)));
                set_offset(offset > _max_probe_length ? offset : _max_probe_length);
                return ebucket;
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
            if (maske)
                return next_bucket + CTZ(maske);
            next_bucket += simd_bytes;
        }
    }

private:
    // Pointers first, then the 32-bit counters, then the empty functor/allocator at the
    // tail. The empty objects take one byte each; placing them last lets them overlap the
    // struct's tail padding instead of forcing 8 bytes of padding before the pointers
    // (sizeof 56 -> 48). Hot-field offsets are unchanged.
    char* _buffer = nullptr; // single allocation base
#if defined(EMH_MAP3_SPLIT_ALLOC)
    char* _pairs_buffer = nullptr; // pairs block base when allocated separately
#endif
    int8_t* EMH_RESTRICT _states = nullptr; // points to _buffer (states at front)
    PairT* EMH_RESTRICT _pairs = nullptr;   // points after states in _buffer
    size_t _num_buckets = 0;
    size_t _mask = 0;
    size_t _num_filled = 0;
    size_t _max_probe_length = 0;
    uint32_t _mlf = static_cast<uint32_t>((1 << 28) / EMH_DEFAULT_LOAD_FACTOR);
    HashT _hasher;
    EqT _eq;
    RawAlloc _alloc;
};

} // namespace emilib3
