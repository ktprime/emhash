// LICENSE:
// File revision: 1.0.1 (not the emhash library release version; see VERSION)
// https://github.com/ktprime/emhash/blob/master/include/emilib/emihset2.hpp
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
#include <iterator>
#include <utility>
#include <cassert>
#include <new>
#include <stdexcept>

#ifdef _MSC_VER
#include <intrin.h>
#ifndef __clang__
#include <zmmintrin.h>
#endif
#elif defined(__x86_64__) || defined(__amd64__) || defined(__i386__) || defined(__i686__) || defined(_M_IX86) ||       \
    defined(_M_X64)
#include <x86intrin.h>
#elif defined(__ARM_ARCH__) || defined(__aarch64__) || defined(__arm__)
#include "sse2neon_min.h"
#endif

// likely/unlikely (emhash/config.hpp already provides these; guard against redefinition)
#ifndef EMH_LIKELY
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
#endif

namespace emilib2 {

#define KEYHASH_MASK(key_hash) (static_cast<uint8_t>(static_cast<uint8_t>(key_hash >> 24) << 1))

#ifndef AVX2_EHASH
const static auto set_simd_empty = _mm_set1_epi8(1);
const static auto set_simd_delete = _mm_set1_epi8(3);
constexpr static uint8_t set_simd_bytes = sizeof(set_simd_empty) / sizeof(uint8_t);

#define SET1_EPI8 _mm_set1_epi8
#define LOADU_EPI8 _mm_loadu_si128
#define MOVEMASK_EPI8 _mm_movemask_epi8
#define CMPEQ_EPI8 _mm_cmpeq_epi8
#elif 1
const static auto set_simd_empty = _mm256_set1_epi8(1);
const static auto set_simd_delete = _mm256_set1_epi8(3);
constexpr static uint8_t set_simd_bytes = sizeof(set_simd_empty) / sizeof(uint8_t);
#define SET1_EPI8 _mm256_set1_epi8
#define LOADU_EPI8 _mm256_loadu_si256
#define MOVEMASK_EPI8 _mm256_movemask_epi8
#define CMPEQ_EPI8 _mm256_cmpeq_epi8
#elif AVX512_EHASH
const static auto set_simd_empty = _mm512_set1_epi8(1);
const static auto set_simd_delete = _mm512_set1_epi8(3);
constexpr static uint8_t set_simd_bytes = sizeof(set_simd_empty) / sizeof(uint8_t);
#define SET1_EPI8 _mm512_set1_epi8
#define LOADU_EPI8 _mm512_loadu_si512
#define MOVEMASK_EPI8 _mm512_movemask_epi8 // avx512 error
#define CMPEQ_EPI8 _mm512_cmpeq_epi16_mask
#endif

// find filled or empty
constexpr static uint8_t stat_bits = sizeof(uint8_t) * 8;
constexpr static uint8_t stat_bytes = sizeof(uint64_t) / sizeof(uint8_t);

#ifndef EMILIB2_SET_CTZ_DEFINED
#define EMILIB2_SET_CTZ_DEFINED
inline static uint32_t set_CTZ(uint64_t n) {
#if defined(_MSC_VER)
    unsigned long index;
#ifdef _WIN64
    _BitScanForward64(&index, n);
#else
    uint32_t lo = static_cast<uint32_t>(n);
    uint32_t hi = static_cast<uint32_t>(n >> 32);
    if (lo != 0) {
        _BitScanForward(&index, lo);
    } else {
        _BitScanForward(&index, hi);
        index += 32;
    }
#endif

#elif 1
    auto index = __builtin_ctzll(n);
#endif

    return static_cast<uint32_t>(index);
}
#endif

/// A cache-friendly hash table with open addressing, linear probing and power-of-two capacity
template <typename KeyT, typename HashT = std::hash<KeyT>, typename EqT = std::equal_to<KeyT>> class HashSet {
private:
    using htype = HashSet<KeyT, HashT, EqT>;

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

    using value_type = KeyT;
    using reference = KeyT&;
    using const_reference = const KeyT&;
    typedef KeyT key_type;
    using hasher = HashT;
    using key_equal = EqT;

    class iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = KeyT;
        using pointer = value_type*;
        using reference = value_type&;

        iterator(htype* hash_set, size_t bucket) : _set(hash_set), _bucket(bucket) {}

        size_t operator-(iterator& r) { return _bucket - r._bucket; }

        size_t bucket() const { return _bucket; }

        iterator& operator++() {
            goto_next_element();
            return *this;
        }

        iterator operator++(int) {
            size_t old_index = _bucket;
            goto_next_element();
            return iterator(_set, old_index);
        }

        reference operator*() const { return _set->_keys[_bucket]; }

        pointer operator->() const { return _set->_keys + _bucket; }

        bool operator==(const iterator& rhs) const { return _bucket == rhs._bucket; }

        bool operator!=(const iterator& rhs) const { return _bucket != rhs._bucket; }

    private:
        void goto_next_element() { _bucket = _set->find_filled_slot(_bucket + 1); }

    public:
        htype* _set;
        size_t _bucket;
    };

    class const_iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = const KeyT;
        using pointer = value_type*;
        using reference = value_type&;

        const_iterator(const iterator& proto) : _set(proto._set), _bucket(proto._bucket) {}
        const_iterator(const htype* hash_set, size_t bucket) : _set(hash_set), _bucket(bucket) {}

        size_t bucket() const { return _bucket; }

        size_t operator-(const_iterator& r) const { return _bucket - r._bucket; }

        const_iterator& operator++() {
            goto_next_element();
            return *this;
        }

        const_iterator operator++(int) {
            size_t old_index = _bucket;
            goto_next_element();
            return const_iterator(_set, old_index);
        }

        reference operator*() const { return _set->_keys[_bucket]; }

        pointer operator->() const { return _set->_keys + _bucket; }

        bool operator==(const const_iterator& rhs) const {
            // DCHECK_EQ_F(_set, rhs._set);
            return _bucket == rhs._bucket;
        }

        bool operator!=(const const_iterator& rhs) const { return _bucket != rhs._bucket; }

    private:
        void goto_next_element() { _bucket = _set->find_filled_slot(_bucket + 1); }

    public:
        const htype* _set;
        size_t _bucket;
    };

    // ------------------------------------------------------------------------

    HashSet() = default;

    explicit HashSet(size_t n) { rehash(n); }

    HashSet(const HashSet& other) {
        try {
            clone(other);
        } catch (...) {
            clear();
            _num_filled = 0;
            release_buffers();
            throw;
        }
    }

    HashSet(HashSet&& other) noexcept { swap(other); }

    HashSet(std::initializer_list<KeyT> il) {
        reserve(il.size());
        for (auto it = il.begin(); it != il.end(); ++it)
            insert(*it);
    }

    // SFINAE-constrained to real iterators (matches emilib3's range ctor shape)
    template <class InputIt, typename = decltype(*std::declval<InputIt&>())> HashSet(InputIt first, InputIt last) {
        reserve(static_cast<size_t>(std::distance(first, last)));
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

    HashSet& operator=(HashSet&& other) {
        if (this != &other) {
            swap(other);
            other.clear();
        }
        return *this;
    }

    ~HashSet() {
        if (need_explicit_dtor()) {
            clear();
        }

        _num_filled = 0;
        release_buffers();
    }

    static constexpr bool is_trivially_copyable() {
#if __cplusplus >= 201103L || _MSC_VER > 1600
        return (std::is_trivially_copyable<KeyT>::value);
#else
        return (std::is_trivially_copyable<KeyT>::value);
#endif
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
            reserve(other._num_buckets / 2); // rehash creates new sentinel
        }

        if (is_trivially_copyable()) {
            memcpy(reinterpret_cast<char*>(_keys), reinterpret_cast<const char*>(other._keys),
                   (_num_buckets + 1) * sizeof(_keys[0]));
            _num_filled = other._num_filled;
        } else {
            try {
                for (auto it = other.cbegin(); it != other.cend(); ++it) {
                    const auto bucket = it.bucket();
                    new (_keys + bucket) KeyT(*it);
                    _states[bucket] = other._states[bucket];
                    ++_num_filled;
                }
            } catch (...) {
                clear();
                _num_filled = 0;
                throw;
            }
            _num_filled = other._num_filled;
            // sentinel already exists (from rehash or unchanged buckets)
        }

        _max_probe_length = other._max_probe_length;
        memcpy(_states, other._states, (_num_buckets + set_simd_bytes) * sizeof(_states[0]));
    }

    void swap(HashSet& other) noexcept {
        std::swap(_hasher, other._hasher);
        std::swap(_eq, other._eq);
        std::swap(_states, other._states);
        std::swap(_keys, other._keys);
        std::swap(_num_buckets, other._num_buckets);
        std::swap(_num_filled, other._num_filled);
        std::swap(_max_probe_length, other._max_probe_length);
        std::swap(_mask, other._mask);
    }

    // -------------------------------------------------------------

    iterator begin() { return {this, find_filled_slot(0)}; }

    const_iterator cbegin() const { return {this, find_filled_slot(0)}; }

    const_iterator begin() const { return cbegin(); }

    iterator end() { return {this, _num_buckets}; }

    const_iterator cend() const { return {this, _num_buckets}; }

    const_iterator end() const { return cend(); }

    size_t size() const { return _num_filled; }

    bool empty() const { return _num_filled == 0; }

    // Returns the number of buckets.
    size_t bucket_count() const { return _num_buckets; }

    /// Returns average number of elements per bucket.
    float load_factor() const { return _num_buckets ? _num_filled / static_cast<float>(_num_buckets) : 0.0f; }

    float max_load_factor() const noexcept { return 7 / 8.0f; }
    void max_load_factor(float) {}

    hasher hash_function() const noexcept { return _hasher; }
    key_equal key_eq() const noexcept { return _eq; }

    constexpr uint64_t max_size() const { return 1ull << (sizeof(_num_buckets) * 8 - 1); }
    constexpr uint64_t max_bucket_count() const { return max_size(); }

    // ------------------------------------------------------------

    template <typename KeyLike> iterator find(const KeyLike& key) { return iterator(this, find_filled_bucket(key)); }

    template <typename KeyLike> const_iterator find(const KeyLike& key) const {
        return const_iterator(this, find_filled_bucket(key));
    }

    template <typename KeyLike> bool contains(const KeyLike& k) const { return find_filled_bucket(k) != _num_buckets; }

    template <typename KeyLike> size_t count(const KeyLike& k) const { return find_filled_bucket(k) != _num_buckets; }

    template <typename K = KeyT> KeyT* try_get(const K& key) noexcept {
        auto bucket = find_filled_bucket(key);
        return bucket == _num_buckets ? nullptr : &_keys[bucket];
    }

    /// Const version of the above
    template <typename K = KeyT> const KeyT* try_get(const K& key) const noexcept {
        auto bucket = find_filled_bucket(key);
        return bucket == _num_buckets ? nullptr : &_keys[bucket];
    }

    // -----------------------------------------------------

    /// Returns a pair consisting of an iterator to the inserted element
    /// (or to the element that prevented the insertion)
    /// and a bool denoting whether the insertion took place.
    std::pair<iterator, bool> insert(const KeyT& key) {
        check_expand_need();
        assert(_num_buckets);
        const auto key_hash = compute_hash(key);
        const auto bucket = find_or_allocate(key, key_hash);

        if (_states[bucket] % 2 == State::EFILLED) {
            return {iterator(this, bucket), false};
        } else {
            _states[bucket] = KEYHASH_MASK(key_hash);
            new (_keys + bucket) KeyT(key);
            _num_filled++;
            return {iterator(this, bucket), true};
        }
    }

    std::pair<iterator, bool> insert(KeyT&& key) {
        check_expand_need();

        const auto key_hash = compute_hash(key);
        const auto bucket = find_or_allocate(key, key_hash);

        if (_states[bucket] % 2 == State::EFILLED) {
            return {iterator(this, bucket), false};
        } else {
            _states[bucket] = KEYHASH_MASK(key_hash);
            new (_keys + bucket) KeyT(std::move(key));
            _num_filled++;
            return {iterator(this, bucket), true};
        }
    }

    std::pair<iterator, bool> emplace(const KeyT& key) { return insert(key); }

    std::pair<iterator, bool> emplace(KeyT&& key) { return insert(std::move(key)); }

    template <class... Args> std::pair<iterator, bool> try_emplace(const KeyT& key, Args&&...) { return insert(key); }
    template <class... Args> std::pair<iterator, bool> try_emplace(KeyT&& key, Args&&...) {
        return insert(std::move(key));
    }

    std::pair<iterator, bool> insert([[maybe_unused]] iterator it, const KeyT& key) { return insert(key); }

    // hint is ignored (the underlying open-addressing layout cannot use it); kept for API parity
    iterator emplace_hint([[maybe_unused]] const_iterator hint, const KeyT& key) { return insert(key).first; }
    iterator emplace_hint([[maybe_unused]] const_iterator hint, KeyT&& key) { return insert(std::move(key)).first; }

    template <typename T> void insert(T beginc, T endc) {
        reserve(endc - beginc + _num_filled);
        for (; beginc != endc; ++beginc) {
            insert(*beginc);
        }
    }

    template <typename T> void insert_unique(T beginc, T endc) {
        reserve(endc - beginc + _num_filled);
        for (; beginc != endc; ++beginc) {
            insert_unique(*beginc);
        }
    }

    /// Same as above, but contains(key) MUST be false
    size_t insert_unique(const KeyT& key) {
        check_expand_need();

        const auto key_hash = compute_hash(key);
        const auto bucket = find_empty_slot(key_hash & _mask, 0);

        _states[bucket] = KEYHASH_MASK(key_hash);
        new (_keys + bucket) KeyT(key);
        _num_filled++;
        return bucket;
    }

    size_t insert_unique(KeyT&& key) {
        check_expand_need();

        const auto key_hash = compute_hash(key);
        const auto bucket = find_empty_slot(key_hash & _mask, 0);

        _states[bucket] = KEYHASH_MASK(key_hash);
        new (_keys + bucket) KeyT(std::move(key));
        _num_filled++;
        return bucket;
    }

    void insert_or_assign(const KeyT& key) {
        check_expand_need();

        const auto key_hash = compute_hash(key);
        const auto bucket = find_or_allocate(key, key_hash);

        // Check if inserting a new value rather than overwriting an old entry
        if (_states[bucket] % 2 == State::EFILLED) {

        } else {
            _states[bucket] = KEYHASH_MASK(key_hash);
            new (_keys + bucket) KeyT(key);
            _num_filled++;
        }
    }

    // -------------------------------------------------------

    /// Erase an element from the hash table.
    /// return false if element was not found
    size_t erase(const KeyT& key) {
        auto bucket = find_filled_bucket(key);
        if (bucket == _num_buckets)
            return 0;

        _erase(bucket);
        return 1;
    }

    iterator erase(const const_iterator& cit) {
        _erase(cit._bucket);
        iterator it(this, cit._bucket);
        return ++it;
    }

    iterator erase(iterator it) {
        _erase(it._bucket);
        return ++it;
    }

    void _erase(const iterator& it) { _erase(it._bucket); }

    static constexpr bool need_explicit_dtor() {
#if __cplusplus >= 201402L || _MSC_VER > 1600 || __clang__
        return !(std::is_trivially_destructible<KeyT>::value);
#else
        return !(std::is_trivially_destructible<KeyT>::value);
#endif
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
    template <typename Con> bool operator!=(const Con& rhs) const noexcept { return !(*this == rhs); }

    void merge(HashSet& rhs) noexcept {
        if (this == &rhs)
            return;
        if (empty()) {
            *this = std::move(rhs);
            return;
        }

        for (auto rit = rhs.begin(); rit != rhs.end();) {
            auto fit = find(*rit);
            if (fit == end()) {
                insert_unique(*rit);
                rit = rhs.erase(rit);
            } else {
                ++rit;
            }
        }
    }

    template <typename Pred> size_t erase_if(Pred pred) {
        auto old_size = size();
        for (auto it = begin(); it != end();) {
            if (pred(*it))
                it = erase(it);
            else
                ++it;
        }
        return old_size - size();
    }

    /// Remove all elements, keeping full capacity.
    void clear() {
        if (need_explicit_dtor()) {
            for (size_t bucket = 0; bucket < _num_buckets; ++bucket) {
                if (_states[bucket] % 2 == State::EFILLED) {
                    _keys[bucket].~KeyT();
                }
                _states[bucket] = State::EEMPTY;
            }
        } else if (_num_filled)
            std::fill_n(_states, _num_buckets, State::EEMPTY);

        _num_filled = 0;
        _max_probe_length = -1;
    }

    void shrink_to_fit() { rehash(_num_filled); }

    bool reserve(uint64_t num_elems) {
        uint64_t required_buckets = static_cast<uint64_t>(num_elems) + num_elems / 8;
        if (EMH_LIKELY(required_buckets < _num_buckets))
            return false;

        rehash(required_buckets + 2);
        return true;
    }

    /// Make room for this many elements
    void rehash(uint64_t num_elems) {
        const uint64_t required_buckets = num_elems;
        // (allocation failure is reported before any member is modified)
        if (EMH_UNLIKELY(required_buckets < _num_filled))
            return;

        auto num_buckets = _num_filled > (1u << 16) ? (1u << 16) : 4;
        while (num_buckets < required_buckets) {
            num_buckets *= 2;
            if (num_buckets > max_size())
                break;
        }

        if (num_buckets > max_size() || num_buckets < _num_filled)
            return;

        auto status_size = (set_simd_bytes + num_buckets) * sizeof(uint8_t);
        status_size += (8 - status_size % 8) % 8;

        auto new_states = static_cast<uint8_t*>(malloc(status_size + (num_buckets + 1) * sizeof(KeyT)));
        if (!new_states)
            throw std::bad_alloc();
        auto new_keys = reinterpret_cast<KeyT*>(new_states + status_size);

        auto old_num_filled = _num_filled;
        auto old_states = _states;
        auto old_keys = _keys;
#if EMH_DUMP
        auto max_probe_length = _max_probe_length;
#endif

        _num_filled = 0;
        _num_buckets = num_buckets;
        _mask = num_buckets - 1;
        _states = new_states;
        _keys = new_keys;

        std::fill_n(_states, num_buckets, State::EEMPTY);
        // find empty tombstone
        std::fill_n(_states + num_buckets, set_simd_bytes / 2, State::EFILLED + 4);
        // find filled tombstone
        std::fill_n(_states + num_buckets + set_simd_bytes / 2, set_simd_bytes / 2, State::EEMPTY + 4);
        // fill last packet zero (tail sentinel for SIMD scan termination)
        // Only the _states ESENTINEL marker is needed; key of the sentinel
        // is never accessed, so no placement-new is required for non-trivial types.
        if (is_trivially_copyable()) {
            memset(reinterpret_cast<char*>(new_keys + num_buckets), 0, sizeof(new_keys[0]));
        }

        _max_probe_length = -1;
#if EMH_DUMP
        auto collision = 0;
#endif

        for (size_t src_bucket = 0; _num_filled < old_num_filled; src_bucket++) {
            if (old_states[src_bucket] % 2 == State::EFILLED) {
                auto& src_key = old_keys[src_bucket];

                const auto key_hash = _hasher(src_key);
                const auto dst_bucket = find_empty_slot(static_cast<size_t>(key_hash & _mask), 0);
#if EMH_DUMP
                collision += _states[key_hash & _mask] % 2 == State::EFILLED;
#endif

                _states[dst_bucket] = KEYHASH_MASK(key_hash);
                new (_keys + dst_bucket) KeyT(std::move(src_key));
                _num_filled += 1;
                src_key.~KeyT();
            }
        }

#if EMH_DUMP
        if (_num_filled > 1000000)
            printf("\t\t\tmax_probe_length/_max_probe_length = %d/%d, collsions = %d, collision = %.2f%%\n",
                   max_probe_length, _max_probe_length, collision, collision * 100.0f / _num_buckets);
#endif

        free(old_states);
    }

private:
    void release_buffers() noexcept {
        free(_states);
        _states = nullptr;
        _keys = nullptr;
        _num_buckets = _mask = 0;
    }

    // raw-bucket fast erase (private: an int key argument would silently
    // convert to a bucket index and erase the wrong element)
    void _erase(size_t bucket) {
        if (need_explicit_dtor())
            _keys[bucket].~KeyT();
        _states[bucket] = State::EDELETE;
        _num_filled -= 1;
        // Propagate empty state leftward only if next bucket is empty,
        // so that lookup probes still reach elements stored after erased slots.
        if (_states[bucket + 1] == State::EEMPTY) {
            while (bucket > 0 && _states[--bucket] == State::EDELETE)
                _states[bucket] = State::EEMPTY;
        }
    }

    // Can we fit another element?
    void check_expand_need() { reserve(_num_filled); }

    // Compute hash with MSan false-positive workaround for uninstrumented std::string
    template <typename KeyLike> auto compute_hash(const KeyLike& key) const {
        EMH_MSAN_UNPOISON(&key, sizeof(key));
        if constexpr (std::is_same<KeyLike, std::string>::value) {
            EMH_MSAN_UNPOISON(key.data(), key.size());
        }
        return _hasher(key);
    }

    // Find the bucket with this key, or return (size_t)-1
    template <typename KeyLike> size_t find_filled_bucket(const KeyLike& key) const {
        const auto key_hash = compute_hash(key);
        auto next_bucket = static_cast<size_t>(key_hash & _mask);
        const char keymask = static_cast<char>(KEYHASH_MASK(key_hash));
        const auto filled = SET1_EPI8(keymask);
        int i = _max_probe_length;

        for (;;) {
            const auto vec =
                LOADU_EPI8(reinterpret_cast<decltype(&set_simd_empty)>(reinterpret_cast<char*>(_states) + next_bucket));
            auto maskf = MOVEMASK_EPI8(CMPEQ_EPI8(vec, filled));

            while (maskf != 0) {
                const auto fbucket = next_bucket + set_CTZ(static_cast<uint64_t>(maskf));
                if (EMH_UNLIKELY(fbucket >= _num_buckets))
                    break; // overflow
                else if (_eq(_keys[fbucket], key))
                    return fbucket;
                maskf &= maskf - 1;
            }

            const auto maske = MOVEMASK_EPI8(CMPEQ_EPI8(vec, set_simd_empty));
            if (maske != 0)
                break;

            next_bucket += set_simd_bytes;
            if (EMH_UNLIKELY(next_bucket >= _num_buckets)) {
                i += next_bucket - _num_buckets;
                next_bucket = 0;
            }

            if (EMH_UNLIKELY((i -= set_simd_bytes) < 0))
                break;
        }

        return _num_buckets;
    }

    // Find the bucket with this key, or return a good empty bucket to place the key in.
    // In the latter case, the bucket is expected to be filled.
    template <typename KeyLike> size_t find_or_allocate(const KeyLike& key, uint64_t key_hash) {
        size_t hole = static_cast<size_t>(-1);
        const char keymask = static_cast<char>(KEYHASH_MASK(key_hash));
        const auto filled = SET1_EPI8(keymask);
        const auto bucket = static_cast<size_t>(key_hash & _mask);
        const auto round = bucket + static_cast<size_t>(_max_probe_length);
        auto next_bucket = bucket, i = bucket;

        for (;;) {
            const auto vec =
                LOADU_EPI8(reinterpret_cast<decltype(&set_simd_empty)>(reinterpret_cast<char*>(_states) + next_bucket));
            auto maskf = MOVEMASK_EPI8(CMPEQ_EPI8(vec, filled));

            // 1. find filled
            while (maskf != 0) {
                const auto fbucket = next_bucket + set_CTZ(static_cast<uint64_t>(maskf));
                if (EMH_UNLIKELY(fbucket >= _num_buckets))
                    break;
                else if (_eq(_keys[fbucket], key))
                    return fbucket;
                maskf &= maskf - 1;
            }

            // 2. find empty
            const auto maske = MOVEMASK_EPI8(CMPEQ_EPI8(vec, set_simd_empty));
            if (maske != 0) {
                const auto ebucket =
                    hole == static_cast<size_t>(-1) ? next_bucket + set_CTZ(static_cast<uint64_t>(maske)) : hole;
                const int offset = static_cast<int>((ebucket - bucket + _num_buckets) & _mask);
                if (EMH_UNLIKELY(offset > _max_probe_length))
                    _max_probe_length = offset;
                return ebucket;
            }

            // 3. find erased
            if (hole == static_cast<size_t>(-1)) {
                const auto maskd = MOVEMASK_EPI8(CMPEQ_EPI8(vec, set_simd_delete));
                if (maskd != 0)
                    hole = next_bucket + set_CTZ(static_cast<uint64_t>(maskd));
            }

            // 4. next round
            next_bucket += set_simd_bytes;
            if (EMH_UNLIKELY(next_bucket >= _num_buckets)) {
                i -= next_bucket - _num_buckets;
                next_bucket = 0;
            }

            if (EMH_UNLIKELY((i += set_simd_bytes) > round))
                break;
        }

        if (EMH_LIKELY(hole != static_cast<size_t>(-1)))
            return hole;

        return find_empty_slot(next_bucket, static_cast<int>(i - bucket));
    }

    size_t find_empty_slot(size_t next_bucket, int offset) {
        constexpr uint64_t EMPTY_MASK = 0x0101010101010101ull;

        while (true) {
#if EMH_X86
            auto maske = *reinterpret_cast<uint64_t*>(_states + next_bucket);
#else
            uint64_t maske;
            memcpy(&maske, _states + next_bucket, sizeof(maske));
#endif
            maske &= EMPTY_MASK;

            if (EMH_LIKELY(maske != 0)) {
                const auto probe = set_CTZ(maske) / stat_bits;
                offset += probe;
                if (EMH_UNLIKELY(offset > _max_probe_length))
                    _max_probe_length = offset;
                const auto ebucket = next_bucket + probe;
                return ebucket;
            }
            next_bucket += stat_bytes;
            offset += stat_bytes;
            if (EMH_UNLIKELY(next_bucket >= _num_buckets)) {
                offset -= next_bucket - _num_buckets;
                next_bucket = 0;
            }
        }
        return 0;
    }

    size_t find_filled_slot(size_t next_bucket) const {
        if (_num_buckets == 0)
            return 0;
        constexpr uint64_t EFILLED_FIND = 0xfefefefefefefefeull;
        while (next_bucket < _num_buckets) {
#if EMH_X86
            const auto maske = ~(*reinterpret_cast<uint64_t*>(_states + next_bucket) | EFILLED_FIND);
#else
            uint64_t maske;
            memcpy(&maske, _states + next_bucket, sizeof(maske));
            maske = ~(maske | EFILLED_FIND);
#endif
            if (EMH_LIKELY(maske != 0))
                return next_bucket + set_CTZ(maske) / stat_bits;
            next_bucket += stat_bytes;
        }
        return _num_buckets;
    }

private:
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wshadow"
#endif
    enum State : uint8_t {
        EFILLED = 0, // Is set with key/value
        EDELETE = 3, // Is inside a search-chain, but is empty
        EEMPTY = 1,  // Never been touched empty
    };
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

    // Empty functors share their byte (and the struct's tail padding) via
    // [[no_unique_address]], so they do not push the pointers past 8 bytes of padding.
    EMH_NO_UNIQUE_ADDRESS HashT _hasher;
    EMH_NO_UNIQUE_ADDRESS EqT _eq;
    uint8_t* _states = nullptr;
    KeyT* _keys = nullptr;
    size_t _num_buckets = 0;
    size_t _mask = 0;
    size_t _num_filled = 0;
    int _max_probe_length =
        -1; // Our longest bucket-brigade is this long. ONLY when we have zero elements is this ever negative (-1).
};

} // namespace emilib2
