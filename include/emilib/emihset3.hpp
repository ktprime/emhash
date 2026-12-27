// LICENSE:
// File revision: 1.1.0 (not the emhash library release version; see VERSION)
// https://github.com/ktprime/emhash/blob/master/include/emilib/emihset3.hpp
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
#include <cstdlib>
#include <cstring>
#include <new>
#include <iterator>
#include <utility>
#include <cassert>
#include <stdexcept>

#ifdef _WIN32
#include <intrin.h>
#elif defined(__x86_64__) || defined(__amd64__) || defined(__i386__) || defined(__i686__) || defined(_M_IX86) ||       \
    defined(_M_X64)
#include <x86intrin.h>
#elif defined(__ARM_ARCH__) || defined(__aarch64__) || defined(__arm__)
#include "sse2neon_min.h"
#endif

#undef EMH_LIKELY
#undef EMH_UNLIKELY

// likely/unlikely
#if defined(__GNUC__) && (__GNUC__ >= 3) && (__GNUC_MINOR__ >= 1) || defined(__clang__)
#define EMH_LIKELY(condition) __builtin_expect(!!(condition), 1)
#define EMH_UNLIKELY(condition) __builtin_expect(!!(condition), 0)
#elif defined(_MSC_VER) && (_MSC_VER >= 1920)
#define EMH_LIKELY(condition) ((condition) ? ((void)__assume(condition), 1) : 0)
#define EMH_UNLIKELY(condition) ((condition) ? 1 : ((void)__assume(!(condition)), 0))
#else
#define EMH_LIKELY(condition) (condition)
#define EMH_UNLIKELY(condition) (condition)
#endif

namespace emilib3 {

#ifndef EMILIB3_STATE_DEFINED
enum State : int8_t {
    EFILLED = -126,
    EDELETE = -127,
    EEMPTY = -128,
    SENTINEL = 127,
    GROUP_INDEX = 15, //> 0
};
#define EMILIB3_STATE_DEFINED
#endif

#ifndef EMILIB3_LOAD_FACTOR_DEFINED
#define EMILIB3_LOAD_FACTOR_DEFINED
#ifndef EMH_DEFAULT_LOAD_FACTOR
constexpr static float EMH_DEFAULT_LOAD_FACTOR = 0.80f;
#endif
constexpr static float EMH_MAX_LOAD_FACTOR = 0.999f;
constexpr static float EMH_MIN_LOAD_FACTOR = 0.25f;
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

#ifndef EMILIB3_CTZ_DEFINED
#define EMILIB3_CTZ_DEFINED
inline static uint32_t CTZ(uint32_t n) {
#if _WIN32
    unsigned long index;
    _BitScanForward(&index, n);
#else
    auto index = __builtin_ctzl((unsigned long)n);
#endif

    return static_cast<uint32_t>(index);
}
#endif

/// A cache-friendly hash table with open addressing, linear probing and power-of-two capacity
template <typename KeyT, typename HashT = std::hash<KeyT>, typename EqT = std::equal_to<KeyT>> class HashSet {
private:
    using htype = HashSet<KeyT, HashT, EqT>;
    using PairT = const KeyT;
    constexpr static uint8_t MXLOAD_FACTOR = 6; // max_load = LOAD_FACTOR / (LOAD_FACTOR + 1)
public:
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wshadow"
#endif
#if EMH_SIZE_TYPE_BIT == 64
    using size_t = uint64_t;
#elif EMH_SIZE_TYPE_BIT == 16
    using size_t = uint16_t;
#else
    using size_t = uint32_t;
#endif
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

    using value_type = PairT;
    using reference = PairT&;
    using const_reference = const PairT&;

    using key_type = KeyT;
    using hasher = HashT;
    using key_equal = EqT;

    template <typename UType, typename std::enable_if<!std::is_integral<UType>::value, int8_t>::type = 0>
    inline int8_t hash_key2(size_t& main_bucket, const UType& key) const {
        EMH_MSAN_UNPOISON(&key, sizeof(key));
        if constexpr (std::is_same<UType, std::string>::value) {
            EMH_MSAN_UNPOISON(key.data(), key.size());
        }
        const auto key_hash = _hasher(key);
        main_bucket = static_cast<size_t>(key_hash & _mask);
        main_bucket -= main_bucket % simd_bytes;
        return static_cast<int8_t>(static_cast<size_t>(key_hash % 253) + static_cast<size_t>(EFILLED));
    }

    template <typename UType, typename std::enable_if<std::is_integral<UType>::value, int8_t>::type = 0>
    inline int8_t hash_key2(size_t& main_bucket, const UType& key) const {
        const auto key_hash = _hasher(key);
        main_bucket = static_cast<size_t>(key_hash & _mask);
        main_bucket -= main_bucket % simd_bytes;
        return static_cast<int8_t>(static_cast<size_t>(key_hash) % 253) + EFILLED;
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
        // iterator(const htype* hash_map, size_t bucket) : _map(hash_map), _bucket(bucket) { init(); }
        iterator(const htype* hash_map, size_t bucket) : _map(hash_map), _bucket(bucket) {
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

    explicit HashSet(size_t n = 4, float lf = EMH_DEFAULT_LOAD_FACTOR) {
        _mlf = static_cast<uint32_t>((1 << 28) / lf);
        rehash(n);
    }

    HashSet(const HashSet& other) {
        try {
            clone(other);
        } catch (...) {
            clear_data();
            _num_filled = 0;
            release_buffers();
            throw;
        }
    }

    HashSet(HashSet&& other) noexcept { swap(other); }

    HashSet(std::initializer_list<value_type> il) {
        rehash(static_cast<size_t>(il.size()));
        for (auto it = il.begin(); it != il.end(); ++it)
            insert(*it);
    }

    // SFINAE-constrained to real iterators: HashSet(3, 5) must be a compile error
    template <class InputIt, typename = decltype(*std::declval<InputIt&>())>
    HashSet(InputIt first, InputIt last, size_t bucket_count = 4) {
        rehash(static_cast<size_t>(std::distance(first, last)) + bucket_count);
        for (; first != last; ++first)
            insert(*first);
    }

    HashSet& operator=(const HashSet& other) {
        if (this != &other) {
            // Copy-and-swap gives the strong exception guarantee: if copying a
            // key throws, *this keeps its old contents and nothing leaks.
            HashSet tmp(other);
            swap(tmp);
        }
        return *this;
    }

    HashSet& operator=(HashSet&& other) noexcept {
        if (this != &other) {
            swap(other);
            other.clear();
        }
        return *this;
    }

    ~HashSet() noexcept {
        clear_data();
        _num_filled = 0;
        release_buffers();
    }

    void clone(const HashSet& other) {
        if (other.size() == 0) {
            clear();
            return;
        }

        clear();

        if (other._num_buckets != _num_buckets) {
            release_buffers();
            _num_filled = _num_buckets = 0;
            rehash(other._num_buckets);
        }

        if (is_trivially_copyable()) {
            memcpy(reinterpret_cast<char*>(_pairs), reinterpret_cast<const char*>(other._pairs),
                   (_num_buckets + 1) * sizeof(_pairs[0]));
            _num_filled = other._num_filled;
        } else {
            try {
                for (auto it = other.cbegin(); it.bucket() != _num_buckets; ++it) {
                    const auto bucket = it.bucket();
                    new (_pairs + bucket) PairT(*it);
                    _states[bucket] = other._states[bucket];
                    ++_num_filled;
                }
            } catch (...) {
                clear_data();
                _num_filled = 0;
                clear_meta();
                throw;
            }
            _num_filled = other._num_filled;
        }

        _max_probe_length = other._max_probe_length;
        _mlf = other._mlf;
        const auto state_size = (simd_bytes + _num_buckets) * sizeof(_states[0]);
        memcpy(_states, other._states, state_size);
    }

    void swap(HashSet& other) noexcept {
        std::swap(_hasher, other._hasher);
        std::swap(_eq, other._eq);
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

    template <typename K = KeyT> iterator find(const K& key) noexcept { return {this, find_filled_bucket(key)}; }

    template <typename K = KeyT> const_iterator find(const K& key) const noexcept {
        return {this, find_filled_bucket(key)};
    }

    template <typename K = KeyT> bool contains(const K& key) const noexcept {
        return find_filled_bucket(key) != _num_buckets;
    }

    template <typename K = KeyT> size_t count(const K& key) const noexcept {
        return find_filled_bucket(key) != _num_buckets;
    }

    template <typename K = KeyT> KeyT* try_get(const K& key) noexcept {
        auto bucket = find_filled_bucket(key);
        return bucket == _num_buckets ? nullptr : &_pairs[bucket];
    }

    template <typename K = KeyT> const KeyT* try_get(const K& key) const noexcept {
        auto bucket = find_filled_bucket(key);
        return bucket == _num_buckets ? nullptr : &_pairs[bucket];
    }

    template <typename Con> bool operator==(const Con& rhs) const noexcept {
        if (size() != rhs.size())
            return false;

        for (auto it = begin(), last = end(); it != last; ++it) {
            auto oi = rhs.find(*it);
            if (oi == rhs.end())
                return false;
        }
        return true;
    }

    template <typename Con> bool operator!=(const Con& rhs) const { return !(*this == rhs); }

    void merge(HashSet& rhs) noexcept {
        if (this == &rhs)
            return;
        if (empty()) {
            *this = std::move(rhs);
            return;
        }

        for (auto rit = rhs.begin(); rit != rhs.end();) {
            auto fit = find(*rit);
            if (fit.bucket() > _mask) {
                insert_unique(*rit);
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
    template <typename K> std::pair<iterator, bool> do_insert(K&& key) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);

        if (bempty) {
            new (_pairs + bucket) PairT(std::forward<K>(key));
            _num_filled++;
        }
        return {{this, bucket}, bempty};
    }

    template <typename K> std::pair<iterator, bool> do_insert(const K& value) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(value, bempty);
        if (bempty) {
            new (_pairs + bucket) PairT(value);
            _num_filled++;
        }
        return {{this, bucket}, bempty};
    }

    template <class... Args> inline std::pair<iterator, bool> emplace(Args&&... args) noexcept {
        return do_insert(std::forward<Args>(args)...);
    }

    // hint is ignored (the underlying open-addressing layout cannot use it); kept for API parity
    template <class... Args> iterator emplace_hint(const_iterator, Args&&... args) noexcept {
        return emplace(std::forward<Args>(args)...).first;
    }

    std::pair<iterator, bool> insert(KeyT&& value) noexcept { return do_insert(std::move(value)); }

    std::pair<iterator, bool> insert(const KeyT& value) noexcept { return do_insert(value); }

    // SFINAE-constrained to real iterators: a bare insert(3, 4) must be a
    // compile error instead of dereferencing ints as range iterators
    template <typename Iter, typename = decltype(*std::declval<Iter&>())> void insert(Iter beginc, Iter endc) noexcept {
        rehash(static_cast<size_t>(endc - beginc) + _num_filled);
        for (; beginc != endc; ++beginc)
            do_insert(*beginc);
    }

    template <class... Args> std::pair<iterator, bool> try_emplace(const KeyT& key, Args&&... args) noexcept {
        // check_expand_need();
        return do_insert(key, std::forward<Args>(args)...);
    }

    template <class... Args> std::pair<iterator, bool> try_emplace(KeyT&& key, Args&&... args) noexcept {
        // check_expand_need();
        return do_insert(std::forward<KeyT>(key), std::forward<Args>(args)...);
    }

    void insert(std::initializer_list<value_type> ilist) noexcept {
        rehash(static_cast<size_t>(ilist.size()) + _num_filled);
        for (auto it = ilist.begin(); it != ilist.end(); ++it)
            (void)do_insert(*it);
    }

    template <typename K> size_t insert_unique(K&& key) noexcept {
        check_expand_need();

        size_t main_bucket;
        const auto key_h2 = hash_key2(main_bucket, key);
        const auto bucket = find_empty_slot(main_bucket, 0);

        set_states(bucket, key_h2);
        new (_pairs + bucket) PairT(std::forward<K>(key));
        _num_filled++;
        return bucket;
    }

    template <class M> std::pair<iterator, bool> insert_or_assign(const KeyT& key) noexcept { return do_assign(key); }
    template <class M> std::pair<iterator, bool> insert_or_assign(KeyT&& key) noexcept {
        return do_assign(std::move(key));
    }

    template <typename K> std::pair<iterator, bool> do_assign(K&& key) noexcept {
        bool bempty = true;
        const auto bucket = find_or_allocate(key, bempty);

        // Check if inserting a new val rather than overwriting an old entry
        if (bempty) {
            new (_pairs + bucket) PairT(std::forward<K>(key));
            _num_filled++;
        }

        return {{this, bucket}, bempty};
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
    void _erase(const iterator& it) noexcept { _erase(it._bucket); }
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
        return !std::is_trivially_destructible<KeyT>::value;
#else
        return !std::is_trivially_destructible<KeyT>::value;
#endif
    }

    static constexpr bool is_trivially_copyable() {
#if __cplusplus >= 201402L || _MSC_VER > 1600
        // is_trivially_copy_constructible
        return std::is_trivially_copyable<KeyT>::value;
#else
        return std::is_trivially_copyable<KeyT>::value;
#endif
    }

    void release_buffers() noexcept {
        free(_states);
        free(_pairs);
        _states = nullptr;
        _pairs = nullptr;
        _num_buckets = _mask = 0;
    }

    void clear_meta() noexcept {
        // init empty tombstone
        std::fill_n(_states, _num_buckets, State::EEMPTY);
        // set filled tombstone
        std::fill_n(_states + _num_buckets, simd_bytes, State::SENTINEL);
        _num_filled = 0;
        _max_probe_length = 0;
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

    /// Make room for this many elements
    void rehash(uint64_t required_buckets) {
        if (required_buckets < _num_filled)
            return;

        uint64_t buckets = _num_filled > (1u << 16) ? (1u << 16) : simd_bytes;
        while (buckets < required_buckets) {
            buckets *= 2;
        }

        assert(buckets < max_size() && buckets > _num_filled);

        const auto num_buckets = static_cast<size_t>(buckets);
        const auto pairs_size = (num_buckets + 1) * sizeof(PairT);
        const auto state_size = (simd_bytes + num_buckets) * sizeof(State);

        auto* new_state = static_cast<decltype(_states)>(malloc(state_size));
        if (!new_state)
            throw std::bad_alloc();
        auto* new_pairs = static_cast<decltype(_pairs)>(malloc(pairs_size));
        if (!new_pairs) {
            free(new_state);
            throw std::bad_alloc();
        }

        auto old_num_filled = _num_filled;
        auto old_states = _states;
        auto old_pairs = _pairs;
        auto old_buckets = _num_buckets;
#if EMH_STATIS
        auto max_probe_length = _max_probe_length;
#endif

        _num_filled = 0;
        _num_buckets = num_buckets;
        _mask = num_buckets - 1;
        _states = new_state;
        _pairs = new_pairs;

        // fill last packet zero (tail sentinel for SIMD scan termination)
        // Only the _states ESENTINEL marker is needed; key of the sentinel
        // is never accessed, so no placement-new is required for non-trivial types.
        if (is_trivially_copyable()) {
            memset(reinterpret_cast<char*>(_pairs + num_buckets), 0, sizeof(_pairs[0]));
        }
        clear_meta();

#if EMH_STATIS
        auto collision = 0;
#endif

        for (size_t src_bucket = old_buckets - 1; _num_filled < old_num_filled; --src_bucket) {
            if (old_states[src_bucket] >= State::EFILLED) {
                auto& src_pair = old_pairs[src_bucket];
                size_t main_bucket;
                const auto key_h2 = hash_key2(main_bucket, src_pair);
                const auto bucket = find_empty_slot(main_bucket, 0);

                set_states(bucket, key_h2);
                new (_pairs + bucket) PairT(std::move(src_pair));
                _num_filled++;
                if (need_explicit_dtor())
                    src_pair.~PairT();
            }
        }

#if EMH_STATIS
        if (_num_filled > 1000000)
            printf("\t\t\tmax_probe_length/_max_probe_length = %d/%d, collsions = %d, collision = %.2f%%\n",
                   max_probe_length, _max_probe_length, collision, collision * 100.0f / _num_buckets);
#endif

        free(old_states);
        free(old_pairs);
    }

private:
    // raw-bucket fast erase (private: an int key argument would silently
    // convert to a bucket index and erase the wrong element)
    void _erase(size_t bucket) noexcept {
        _num_filled -= 1;
        if (need_explicit_dtor())
            _pairs[bucket].~PairT();
#if 1
        const auto gbucket = bucket / simd_bytes * simd_bytes;
        _states[bucket] = group_mask(gbucket) == State::EEMPTY ? State::EEMPTY : State::EDELETE;
#else
        _states[bucket] = State::EDELETE;
        if (EMH_UNLIKELY(_num_filled == 0))
            clear_meta();
#endif
    }

    // Can we fit another element?
    void check_expand_need() { reserve(_num_filled); }

    // Prefetch for read operations (find)
    static void prefetch_read(char* ctrl) {
#ifndef EMH_NO_READ_PREFETCH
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
    static void prefetch_heap_block(char* ctrl) {
#ifndef EMH_NO_PREFETCH
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
        _mm_prefetch(reinterpret_cast<const char*>(ctrl), _MM_HINT_T0);
#elif defined(_MSC_VER)
        _mm_prefetch(reinterpret_cast<const char*>(ctrl));
#elif defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(static_cast<const void*>(ctrl));
#endif
#endif // EMH_NO_PREFETCH
    }

    inline int8_t group_mask(size_t gbucket) const noexcept { return _states[gbucket + simd_bytes - 1]; }

    void set_states(size_t ebucket, int8_t key_h2) noexcept { _states[ebucket] = key_h2; }

    inline void set_offset(size_t offset) noexcept { _max_probe_length = offset; }

    inline size_t get_next_bucket(size_t next_bucket, size_t offset) const noexcept {
#if EMH_PSL_LINEAR == 1
        if (offset < 7) // || _num_buckets < 32 * simd_bytes)
            next_bucket += simd_bytes * offset;
        else
            next_bucket += _num_buckets / 8 + simd_bytes;
#else
        next_bucket += 3 * simd_bytes;
        if (next_bucket >= _num_buckets)
            next_bucket += simd_bytes;
#endif
        return next_bucket & _mask;
    }

    // Find the bucket with this key, or return (size_t)-1
    template <typename K> size_t find_filled_bucket(const K& key) const noexcept {
        size_t main_bucket;
        size_t offset = 0;
        const auto filled = SET1_EPI8(hash_key2(main_bucket, key));
        auto next_bucket = main_bucket;

        do {
            const auto vec = LOAD_EPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[next_bucket]));
            auto maskf = static_cast<uint32_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, filled)));
            if (maskf) {
                prefetch_read(reinterpret_cast<char*>(&_pairs[next_bucket]));
                do {
                    const auto fbucket = next_bucket + CTZ(maskf);
                    if (EMH_LIKELY(_eq(_pairs[fbucket], key)))
                        return fbucket;
                } while (maskf &= maskf - 1);
            }

            if (group_mask(next_bucket) == State::EEMPTY)
                return _num_buckets;
            if (offset >= _max_probe_length)
                return _num_buckets;
            next_bucket = get_next_bucket(next_bucket, ++offset);
        } while (true);

        return _num_buckets;
    }

    // Find the bucket with this key, or return a good empty bucket to place the key in.
    // In the later case, the bucket is expected to be filled.
    template <typename K> size_t find_or_allocate(const K& key, bool& bnew) noexcept {
        const size_t required_buckets = static_cast<size_t>(static_cast<uint64_t>(_num_filled) * _mlf >> 28);
        if (EMH_UNLIKELY(required_buckets >= _num_buckets))
            rehash(required_buckets + 2);

        size_t main_bucket;
        const auto key_h2 = hash_key2(main_bucket, key);
        prefetch_write((char*)&_pairs[main_bucket]);
        const auto filled = SET1_EPI8(key_h2);
        auto next_bucket = main_bucket;
        size_t offset = 0u;
        constexpr size_t chole = static_cast<size_t>(-1);
        size_t hole = chole;

        do {
            const auto vec = LOAD_EPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[next_bucket]));
            auto maskf = static_cast<uint32_t>(MOVEMASK_EPI8(CMPEQ_EPI8(vec, filled)));

            // 1. find filled
            while (maskf != 0) {
                const auto fbucket = next_bucket + CTZ(maskf);
                if (_eq(_pairs[fbucket], key)) {
                    bnew = false;
                    return fbucket;
                }
                maskf &= maskf - 1;
            }

            if (hole == chole) {
                // 2. find empty
                const auto maskd = static_cast<uint32_t>(MOVEMASK_EPI8(CMPGT_EPI8(simd_filled, vec)));
                if (group_mask(next_bucket) == State::EEMPTY) {
                    hole = next_bucket + CTZ(maskd);
                    set_states(hole, key_h2);
                    return hole;
                } else if (maskd != 0) {
                    hole = next_bucket + CTZ(maskd);
                }
            }

            // 4. next round
            next_bucket = get_next_bucket(next_bucket, ++offset);

        } while (EMH_UNLIKELY(offset <= _max_probe_length));

        if (hole != chole) {
            set_states(hole, key_h2);
            return hole;
        }

        const auto ebucket = find_empty_slot(next_bucket, offset);
        // prefetch_heap_block((char*)&_pairs[ebucket]);
        set_states(ebucket, key_h2);

        return ebucket;
    }

    inline size_t empty_delete(size_t gbucket) const noexcept {
        const auto vec = LOAD_EPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[gbucket]));
        return static_cast<size_t>(MOVEMASK_EPI8(CMPGT_EPI8(simd_filled, vec)));
    }

    inline size_t filled_mask(size_t gbucket) const noexcept {
        const auto vec = LOAD_EPI8(reinterpret_cast<decltype(&simd_empty)>(&_states[gbucket]));
        return static_cast<size_t>(MOVEMASK_EPI8(CMPGT_EPI8(vec, simd_delete)));
    }

    size_t find_empty_slot(size_t next_bucket, size_t offset) noexcept {
        do {
            const auto maske = empty_delete(next_bucket);
            if (maske != 0) {
                const auto ebucket = CTZ(maske) + next_bucket;
                prefetch_write(reinterpret_cast<char*>(&_pairs[ebucket]));
                if (offset > _max_probe_length)
                    set_offset(offset);
                return ebucket;
            }
            next_bucket = get_next_bucket(next_bucket, static_cast<size_t>(++offset));
        } while (true);

        return 0;
    }

    size_t find_filled_slot(size_t next_bucket) const noexcept {
        if (EMH_UNLIKELY(_num_filled == 0))
            return _num_buckets;
        // next_bucket -= next_bucket % simd_bytes;
        while (true) {
            const auto maske = filled_mask(next_bucket);
            if (maske)
                return next_bucket + CTZ(maske);
            next_bucket += simd_bytes;
        }
        return 0;
    }

private:
    // Pointers first, then the 32-bit counters, then the empty functors at the tail: the
    // empty objects take one byte each and otherwise force 8 bytes of padding before the
    // pointers. Keeping them last overlaps that byte with the struct's tail padding, so
    // sizeof shrinks 48 -> 40 with the hot-field offsets unchanged.
    int8_t* _states = nullptr;
    KeyT* _pairs = nullptr;
    size_t _num_buckets = 0;
    size_t _mask = 0;
    size_t _num_filled = 0;
    size_t _max_probe_length = 0;
    uint32_t _mlf = static_cast<uint32_t>((1 << 28) / EMH_DEFAULT_LOAD_FACTOR);
    HashT _hasher;
    EqT _eq;
};

} // namespace emilib3
