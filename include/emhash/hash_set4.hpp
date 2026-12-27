// File revision: 1.4.5 (not the emhash library release version; see VERSION)
// https://github.com/ktprime/emhash/blob/master/hash_set4.hpp
//
// Licensed under the MIT License <http://opensource.org/licenses/MIT>.
// SPDX-License-Identifier: MIT
// Copyright (c) 2019-2026 Huang Yuanbing & bailuzhou AT 163.com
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
#include <cstdlib>
#include <stdexcept>
#include <type_traits>
#include <cassert>
#include <utility>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>

// wyhash is now provided by config.hpp (emh_wyhash / wyhash alias)

#ifdef _WIN32
#include <intrin.h>
#ifdef _WIN64
#if defined(_MSC_VER)
#pragma intrinsic(_umul128)
#endif
#endif
#endif

namespace emhash4 {

// std::is_trivial is deprecated in C++26 (P3242R1); this is its exact definition.
template <typename T>
struct is_trivial_key : std::integral_constant<bool, std::is_trivially_default_constructible<T>::value &&
                                                         std::is_trivially_copyable<T>::value> {};

constexpr uint32_t MASK_BIT = sizeof(uint8_t) * 8;
constexpr uint32_t SIZE_BIT = sizeof(size_t) * 8;

static inline uint32_t CTZ(size_t n) {
#if defined(__x86_64__) || defined(_WIN32) || (__BYTE_ORDER__ && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)

#elif __BIG_ENDIAN__ || (__BYTE_ORDER__ && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    n = __builtin_bswap64(n);
#else
    // Portable endianness detection without strict aliasing violation
    uint32_t endianness = 0x12345678;
    unsigned char first_byte;
    std::memcpy(&first_byte, &endianness, 1);
    if (first_byte == 0x12)
        n = __builtin_bswap64(n);
#endif

#ifdef _WIN32
#if defined(_WIN64) || defined(_M_X64)
    unsigned long index;
    _BitScanForward64(&index, n);
#else
    unsigned long index;
    if (static_cast<unsigned long>(n) != 0)
        _BitScanForward(&index, static_cast<unsigned long>(n));
    else {
        _BitScanForward(&index, static_cast<unsigned long>(n >> 32));
        index += 32;
    }
#endif
#elif defined(__LP64__) || (SIZE_MAX == UINT64_MAX) || defined(__x86_64__)
    int32_t index = __builtin_ctzll(n);
#else
    int32_t index = __builtin_ctzl(n);
#endif

    return static_cast<uint32_t>(index);
}

/// A cache-friendly hash table with open addressing, linear probing and power-of-two capacity
template <typename KeyT, typename HashT = std::hash<KeyT>, typename EqT = std::equal_to<KeyT>,
          typename AllocT = std::allocator<KeyT>>
class HashSet {
    static_assert(std::is_invocable_v<HashT, const KeyT&>, "HashT must be callable with const KeyT&");
    static_assert(std::is_invocable_v<EqT, const KeyT&, const KeyT&>,
                  "EqT must be callable with (const KeyT&, const KeyT&)");

public:
#if EMH_SIZE_TYPE_BIT == 64
    using size_type = uint64_t;
#elif EMH_SIZE_TYPE_BIT == 16
    using size_type = uint16_t;
#else
    using size_type = uint32_t;
#endif

    using htype = HashSet<KeyT, HashT, EqT, AllocT>;
    using allocator_type = AllocT;
    using PairT = std::pair<KeyT, uint32_t>;
    using PairAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<PairT>;
    using PairAllocTraits = std::allocator_traits<PairAlloc>;
    static constexpr bool bInCacheLine = sizeof(PairT) < 64 * 2 / 3;
    static constexpr uint32_t INACTIVE = ~static_cast<uint32_t>(0);

    using value_type = KeyT;
    using reference = KeyT&;
    using pointer = KeyT*;
    using const_reference = const KeyT&;

    class const_iterator;
    class iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = KeyT;
        using pointer = value_type*;
        using reference = value_type&;

        explicit iterator(const const_iterator& it)
            : _set(it._set), _bmask(it._bmask), _bucket(it._bucket), _from(it._from) {}
        iterator(const htype* hash_set, size_type bucket, bool) : _set(hash_set), _bucket(bucket) { init(); }
        iterator(const htype* hash_set, size_type bucket) : _set(hash_set), _bucket(bucket) {
            _from = size_type(0);
            _bmask = static_cast<size_t>(0);
        }

        void init() {
            _from = (_bucket / SIZE_BIT) * SIZE_BIT;
            if (_bucket < _set->bucket_count()) {
                memcpy(&_bmask, _set->_bitmask + _from / SIZE_BIT * sizeof(size_t), sizeof(_bmask));
                _bmask |= (1ull << _bucket % SIZE_BIT) - 1;
                _bmask = ~_bmask;
            } else {
                _bmask = static_cast<size_t>(0);
            }
        }

        // next() is called after erase(), which already cleared the current
        // bucket's bit via it.erase(). We only need to find the next filled
        // bucket without clearing any bit (unlike operator++ which must clear
        // the current bit before advancing).
        iterator& next() {
            goto_next_element();
            return *this;
        }

        void erase(size_type bucket) {
            // assert (_bucket / SIZE_BIT == bucket / SIZE_BIT);
            _bmask &= ~(1ull << (bucket % SIZE_BIT));
        }

        iterator& operator++() {
            _bmask &= _bmask - 1;
            goto_next_element();
            return *this;
        }

        iterator operator++(int) {
            iterator old = *this;
            _bmask &= _bmask - 1;
            goto_next_element();
            return old;
        }

        reference operator*() const { return _set->_pairs[_bucket].first; }

        pointer operator->() const { return &(_set->_pairs[_bucket].first); }

        bool operator==(const iterator& rhs) const { return _bucket == rhs._bucket; }

        bool operator!=(const iterator& rhs) const { return _bucket != rhs._bucket; }

        size_type bucket() const { return _bucket; }

    private:
        void goto_next_element() {
            if (EMH_LIKELY(_bmask != 0)) {
                _bucket = _from + CTZ(_bmask);
                return;
            }

            do {
                memcpy(&_bmask, _set->_bitmask + (_from += SIZE_BIT) / SIZE_BIT * sizeof(size_t), sizeof(_bmask));
                _bmask = ~_bmask;
            } while (_bmask == 0);

            _bucket = _from + CTZ(_bmask);
        }

    public:
        const htype* _set;
        size_t _bmask = 0;
        size_type _bucket;
        size_type _from;
    };

    class const_iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = const KeyT;
        using pointer = value_type*;
        using reference = value_type&;

        const_iterator(const iterator& it) : _set(it._set), _bmask(it._bmask), _bucket(it._bucket), _from(it._from) {}
        const_iterator(const htype* hash_set, size_type bucket, bool) : _set(hash_set), _bucket(bucket) { init(); }
        const_iterator(const htype* hash_set, size_type bucket) : _set(hash_set), _bucket(bucket) {
            _from = size_type(0);
            _bmask = static_cast<size_t>(0);
        }

        void init() {
            _from = (_bucket / SIZE_BIT) * SIZE_BIT;
            if (_bucket < _set->bucket_count()) {
                memcpy(&_bmask, _set->_bitmask + _from / SIZE_BIT * sizeof(size_t), sizeof(_bmask));
                _bmask |= (1ull << _bucket % SIZE_BIT) - 1;
                _bmask = ~_bmask;
            } else {
                _bmask = static_cast<size_t>(0);
            }
        }

        const_iterator& operator++() {
            goto_next_element();
            return *this;
        }

        const_iterator operator++(int) {
            const_iterator old = *this;
            goto_next_element();
            return old;
        }

        reference operator*() const { return _set->_pairs[_bucket].first; }

        pointer operator->() const { return &(_set->_pairs[_bucket].first); }

        bool operator==(const const_iterator& rhs) const { return _bucket == rhs._bucket; }

        bool operator!=(const const_iterator& rhs) const { return _bucket != rhs._bucket; }

        size_type bucket() const { return _bucket; }

    private:
        void goto_next_element() {
            _bmask &= _bmask - 1;
            if (EMH_LIKELY(_bmask != 0)) {
                _bucket = _from + CTZ(_bmask);
                return;
            }

            do {
                memcpy(&_bmask, _set->_bitmask + (_from += SIZE_BIT) / SIZE_BIT * sizeof(size_t), sizeof(_bmask));
                _bmask = ~_bmask;
            } while (_bmask == 0);

            _bucket = _from + CTZ(_bmask);
        }

    public:
        const htype* _set;
        size_t _bmask = 0;
        size_type _bucket;
        size_type _from;
    };

    // ------------------------------------------------------------------------

    static size_type alloc_count(size_type num_buckets) {
        const auto num_byte = num_buckets / 8;
        const auto total_bytes = (2 + num_buckets) * sizeof(PairT) + num_byte + sizeof(size_t);
        return static_cast<size_type>((total_bytes + sizeof(PairT) - 1) / sizeof(PairT));
    }

    // Minimal empty state without allocating, used by the copy constructors
    // before copy_from() populates the table.
    void init_empty() noexcept {
        _num_buckets = 0;
        _mask = 0;
        _pairs = nullptr;
        _bitmask = nullptr;
        _num_filled = 0;
        _last = 0;
        _mlf = static_cast<uint32_t>((1 << 27) / 0.95f);
    }

    // Destroy keys and release the buffer using the allocator that allocated it.
    void release_all() noexcept {
        if (need_explicit_dtor())
            clearkv();
        dealloc_bucket(_pairs, _num_buckets);
        _pairs = nullptr;
        _bitmask = nullptr;
        _num_buckets = 0;
        _mask = 0;
        _last = 0;
        _num_filled = 0;
    }

    // Adopt other's storage and leave other empty without touching allocator,
    // hasher or key_equal.
    void steal_storage_from(HashSet& other) noexcept {
        _pairs = other._pairs;
        _bitmask = other._bitmask;
        _num_buckets = other._num_buckets;
        _mask = other._mask;
        _last = other._last;
        _num_filled = other._num_filled;
        other._pairs = nullptr;
        other._bitmask = nullptr;
        other._num_buckets = 0;
        other._mask = 0;
        other._last = 0;
        other._num_filled = 0;
    }

    // Move other's keys into storage allocated with this set's allocator.
    // Requires *this to be empty with no storage; on success other is released,
    // on failure *this is left empty and the exception is rethrown.
    void move_elements_from(HashSet& other) {
        try {
            if (other._num_filled != 0) {
                reserve(other._num_filled);
                for (auto it = other.begin(); it != other.end(); ++it)
                    (void)insert_unique(std::move(*it));
            }
        } catch (...) {
            if (need_explicit_dtor())
                clearkv();
            dealloc_bucket(_pairs, _num_buckets);
            _pairs = nullptr;
            _bitmask = nullptr;
            _num_buckets = 0;
            _mask = 0;
            _last = 0;
            _num_filled = 0;
            throw;
        }
        other.release_all();
    }

    // Copy other into *this, which must be in the init_empty() state.
    // If a key copy throws, destroy only the keys actually constructed and
    // release the buffer before rethrowing.
    void copy_from(const HashSet& other) {
        try {
            _pairs = alloc_bucket(other._num_buckets);
            _num_buckets = other._num_buckets;
            clone(other);
        } catch (...) {
            if (need_explicit_dtor())
                clearkv();
            _num_filled = 0;
            dealloc_bucket(_pairs, _num_buckets);
            _pairs = nullptr;
            _bitmask = nullptr;
            _num_buckets = 0;
            throw;
        }
    }

    PairT* alloc_bucket(size_type num_buckets) { return PairAllocTraits::allocate(_alloc, alloc_count(num_buckets)); }

    void dealloc_bucket(PairT* pairs, size_type num_buckets) {
        if (pairs)
            PairAllocTraits::deallocate(_alloc, pairs, alloc_count(num_buckets));
    }

    allocator_type get_allocator() const { return allocator_type(_alloc); }

    void init(size_type bucket, float load_factor = 0.95f) {
        _num_buckets = 0;
        _mask = 0;
        _pairs = nullptr;
        _bitmask = nullptr;
        _num_filled = 0;
        max_load_factor(load_factor);
        reserve(bucket);
    }

    explicit HashSet(size_type bucket = 4, float load_factor = 0.95f) { init(bucket, load_factor); }

    explicit HashSet(const allocator_type& alloc) : _alloc(alloc) { init(4, 0.95f); }

    HashSet(size_type bucket, float load_factor, const allocator_type& alloc) : _alloc(alloc) {
        init(bucket, load_factor);
    }

    HashSet(const HashSet& other)
        : _hasher(other._hasher), _eq(other._eq),
          _alloc(PairAllocTraits::select_on_container_copy_construction(other._alloc)) {
        init_empty();
        copy_from(other);
    }

    HashSet(const HashSet& other, const allocator_type& alloc)
        : _hasher(other._hasher), _eq(other._eq), _alloc(alloc) {
        init_empty();
        copy_from(other);
    }

    HashSet(HashSet&& other) noexcept(std::is_nothrow_move_constructible<PairAlloc>::value &&
                                      std::is_nothrow_move_constructible<HashT>::value &&
                                      std::is_nothrow_move_constructible<EqT>::value)
        : _hasher(std::move(other._hasher)), _eq(std::move(other._eq)), _alloc(std::move(other._alloc)) {
        _mlf = other._mlf;
        steal_storage_from(other);
    }

    HashSet(HashSet&& other, const allocator_type& alloc)
        noexcept(PairAllocTraits::is_always_equal::value && std::is_nothrow_move_constructible<HashT>::value &&
                 std::is_nothrow_move_constructible<EqT>::value)
        : _hasher(std::move(other._hasher)), _eq(std::move(other._eq)), _alloc(alloc) {
        if (_alloc == other._alloc) {
            _mlf = other._mlf;
            steal_storage_from(other);
        } else {
            init_empty();
            _mlf = other._mlf;
            move_elements_from(other);
        }
    }

    HashSet(std::initializer_list<value_type> il, size_t n = 8) {
        static_cast<void>(n); // unused parameter
        init(static_cast<size_type>(il.size()));
        for (auto it = il.begin(); it != il.end(); ++it)
            insert(*it);
    }

    HashSet& operator=(const HashSet& other) {
        if (this != &other) {
            // Copy-and-swap gives the strong exception guarantee: if copying a
            // key throws, *this keeps its old contents and nothing leaks.
            if constexpr (PairAllocTraits::propagate_on_container_copy_assignment::value) {
                HashSet tmp(other, other.get_allocator());
                swap(tmp);
            } else {
                HashSet tmp(other, get_allocator());
                swap(tmp);
            }
        }
        return *this;
    }

    HashSet& operator=(HashSet&& other) noexcept(
        (PairAllocTraits::propagate_on_container_move_assignment::value || PairAllocTraits::is_always_equal::value) &&
        std::is_nothrow_move_assignable<PairAlloc>::value && std::is_nothrow_move_assignable<HashT>::value &&
        std::is_nothrow_move_assignable<EqT>::value) {
        if (this != &other) {
            if constexpr (PairAllocTraits::propagate_on_container_move_assignment::value) {
                release_all();
                _alloc = std::move(other._alloc);
                _hasher = std::move(other._hasher);
                _eq = std::move(other._eq);
                _mlf = other._mlf;
                steal_storage_from(other);
            } else if (_alloc == other._alloc) {
                release_all();
                _hasher = std::move(other._hasher);
                _eq = std::move(other._eq);
                _mlf = other._mlf;
                steal_storage_from(other);
            } else {
                // Unequal non-propagating allocators: storage owned by other cannot
                // be adopted, so move its keys into storage from our allocator.
                release_all();
                _hasher = std::move(other._hasher);
                _eq = std::move(other._eq);
                _mlf = other._mlf;
                move_elements_from(other);
            }
        }
        return *this;
    }

    ~HashSet() {
        if (need_explicit_dtor())
            clearkv();

        dealloc_bucket(_pairs, _num_buckets);
    }

    void clone(const HashSet& other) {
        _hasher = other._hasher;
        // _eq is copied by the copy constructors (copy-construct, so EqT need
        // not be copy-assignable).
        _num_buckets = other._num_buckets;
        _num_filled = 0;
        _mask = other._mask;
        _mlf = other._mlf;
        _last = other._last;
        _bitmask = decltype(_bitmask)(reinterpret_cast<uint8_t*>(_pairs) + (reinterpret_cast<uint8_t*>(other._bitmask) -
                                                                            reinterpret_cast<uint8_t*>(other._pairs)));
        auto opairs = other._pairs;

        if (std::is_trivially_copyable<KeyT>::value) {
            memcpy(static_cast<void*>(_pairs), opairs, _num_buckets * sizeof(PairT));
            // For trivially-copyable types, copy tail sentinels and bitmask too.
            memcpy(static_cast<void*>(_pairs + _num_buckets), opairs + _num_buckets,
                   2 * sizeof(PairT) + _num_buckets / 8 + sizeof(size_t));
            _num_filled = other._num_filled;
        } else {
            // Mark every bucket empty first so a throwing key copy never leaves
            // a slot marked occupied.
            for (size_type bucket = 0; bucket < _num_buckets; bucket++)
                _pairs[bucket].second = INACTIVE;
            for (size_type bucket = 0; bucket < _num_buckets; bucket++) {
                const auto next_bucket = opairs[bucket].second;
                if (next_bucket != INACTIVE) {
                    new (_pairs + bucket) PairT(opairs[bucket]);
                    ++_num_filled;
                }
            }
            // For non-trivially-copyable types, only copy bucket field (.second) of tail
            // sentinels and bitmask separately (memcpy of whole PairT reads uninitialized key).
            _pairs[_num_buckets].second = opairs[_num_buckets].second;
            _pairs[_num_buckets + 1].second = opairs[_num_buckets + 1].second;
            memcpy(_bitmask, other._bitmask, _num_buckets / 8 + sizeof(size_t));
        }
    }

    inline void swap(HashSet& other) noexcept {
        std::swap(_hasher, other._hasher);
        std::swap(_eq, other._eq);
        std::swap(_alloc, other._alloc);
        std::swap(_pairs, other._pairs);
        std::swap(_num_buckets, other._num_buckets);
        std::swap(_num_filled, other._num_filled);
        std::swap(_mask, other._mask);
        std::swap(_last, other._last);
        std::swap(_mlf, other._mlf);
        std::swap(_bitmask, other._bitmask);
    }

    // -------------------------------------------------------------

    iterator begin() {
        if (empty())
            return {this, _num_buckets};

        size_type bucket = 0;
        while (_bitmask[bucket / MASK_BIT] & (1 << (bucket % MASK_BIT))) {
            ++bucket;
        }
        return {this, bucket, true};
    }

    const_iterator cbegin() const {
        if (empty())
            return {this, _num_buckets};

        size_type bucket = 0;
        while (_bitmask[bucket / MASK_BIT] & (1 << (bucket % MASK_BIT))) {
            ++bucket;
        }
        return {this, bucket, true};
    }

    const_iterator begin() const { return cbegin(); }

    iterator end() { return {this, _num_buckets}; }

    const_iterator cend() const { return {this, _num_buckets}; }

    const_iterator end() const { return cend(); }

    size_type size() const { return _num_filled; }

    bool empty() const { return _num_filled == 0; }

    // Returns the number of buckets.
    size_type bucket_count() const { return _num_buckets; }

    /// Returns average number of elements per bucket.
    float load_factor() const { return static_cast<float>(_num_filled) / (_num_buckets + 0.01f); }

    const HashT& hash_function() const { return _hasher; }

    const EqT& key_eq() const { return _eq; }

    constexpr float max_load_factor() const { return (1 << 27) / static_cast<float>(_mlf); }

    void max_load_factor(float value) {
        if (value < 0.9999f && value > 0.2f)
            _mlf = static_cast<uint32_t>((1 << 27) / value);
    }

    constexpr uint64_t max_size() const { return (1ull << (sizeof(_num_buckets) * 8 - 1)); }
    constexpr uint64_t max_bucket_count() const { return max_size(); }

    size_type bucket_main() const {
        size_type bucket_size = 0;
        for (size_type bucket = 0; bucket < _num_buckets; ++bucket) {
            if (_pairs[bucket].second == bucket)
                bucket_size++;
        }
        return bucket_size;
    }

#ifdef EMH_STATIS
    // Returns the bucket number where the element with key k is located.
    size_type bucket(const KeyT& key) const {
        const auto bucket = hash_bucket(key) & _mask;
        const auto next_bucket = _pairs[bucket].second;
        if (next_bucket == INACTIVE)
            return 0;
        else if (bucket == next_bucket)
            return bucket + 1;

        const auto& bucket_key = _pairs[bucket].first;
        return (hash_bucket(bucket_key) & _mask) + 1;
    }

    // Returns the number of elements in bucket n.
    size_type bucket_size(const size_type bucket) const {
        auto next_bucket = _pairs[bucket].second;
        if (next_bucket == INACTIVE)
            return 0;

        next_bucket = hash_bucket(_pairs[bucket].first) & _mask;
        size_type bucket_size = 1;

        // iterator each item in current main bucket
        while (true) {
            const auto nbucket = _pairs[next_bucket].second;
            if (nbucket == next_bucket) {
                break;
            }
            bucket_size++;
            next_bucket = nbucket;
        }
        return bucket_size;
    }

    size_type get_main_bucket(const size_type bucket) const {
        auto next_bucket = _pairs[bucket].second;
        if (next_bucket == INACTIVE)
            return INACTIVE;

        const auto& bucket_key = _pairs[bucket].first;
        const auto main_bucket = hash_bucket(bucket_key) & _mask;
        return main_bucket;
    }

    int get_cache_info(size_type bucket, size_type next_bucket) const {
        auto pbucket = reinterpret_cast<uintptr_t>(&_pairs[bucket]);
        auto pnext = reinterpret_cast<uintptr_t>(&_pairs[next_bucket]);
        if (pbucket / 64 == pnext / 64)
            return 0;
        auto diff = pbucket > pnext ? (pbucket - pnext) : pnext - pbucket;
        if (diff < 127 * 64)
            return diff / 64 + 1;
        return 127;
    }

    int get_bucket_info(const size_type bucket, size_type steps[], const size_type slots) const {
        auto next_bucket = _pairs[bucket].second;
        if (next_bucket == INACTIVE)
            return -1;

        const auto& bucket_key = _pairs[bucket].first;
        const auto main_bucket = hash_bucket(bucket_key) & _mask;
        if (main_bucket != bucket)
            return 0;
        else if (next_bucket == bucket)
            return 1;

        steps[get_cache_info(bucket, next_bucket) % slots]++;
        size_type ibucket_size = 2;
        // find a new empty and linked it to tail
        while (true) {
            const auto nbucket = _pairs[next_bucket].second;
            if (nbucket == next_bucket)
                break;

            steps[get_cache_info(nbucket, next_bucket) % slots]++;
            ibucket_size++;
            next_bucket = nbucket;
        }
        return ibucket_size;
    }

    void dump_statics() const {
        size_type buckets[129] = {0};
        size_type steps[129] = {0};
        for (size_type bucket = 0; bucket < _num_buckets; ++bucket) {
            auto bsize = get_bucket_info(bucket, steps, 128);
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
            printf("  %2u  %8u  %.2lf  %.2lf\n", i, bucketsi, bucketsi * 100.0 * i / _num_filled,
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
            _num_filled, _num_filled * 1.0 / sumb, sizeof(PairT), (collision * 100.0 / _num_filled),
            (collision - steps[0]) * 100.0 / _num_filled, finds * 1.0 / _num_filled);
        assert(sumn == _num_filled);
        assert(sumc == collision);
    }
#endif

    // ------------------------------------------------------------

    inline iterator find(const KeyT& key) noexcept { return {this, find_filled_bucket(key)}; }

    inline const_iterator find(const KeyT& key) const noexcept { return {this, find_filled_bucket(key)}; }

    inline bool contains(const KeyT& key) const noexcept { return find_filled_bucket(key) != _num_buckets; }

    inline size_type count(const KeyT& key) const noexcept { return find_filled_bucket(key) == _num_buckets ? 0 : 1; }

    /// Returns a pair consisting of an iterator to the inserted element
    /// (or to the element that prevented the insertion)
    /// and a bool denoting whether the insertion took place.
    std::pair<iterator, bool> insert(const KeyT& key) {
        check_expand_need();
        const auto bucket = find_or_allocate(key);
        if (_pairs[bucket].second == INACTIVE) {
            new_key(key, bucket);
            return {{this, bucket}, true};
        } else {
            return {{this, bucket}, false};
        }
    }

    std::pair<iterator, bool> insert(KeyT&& key) {
        check_expand_need();
        const auto bucket = find_or_allocate(key);
        if (_pairs[bucket].second == INACTIVE) {
            new_key(std::move(key), bucket);
            return {{this, bucket}, true};
        } else {
            return {{this, bucket}, false};
        }
    }

    void insert(std::initializer_list<value_type> ilist) {
        reserve(static_cast<size_type>(ilist.size()) + _num_filled);
        for (auto begin = ilist.begin(); begin != ilist.end(); ++begin) {
            insert(*begin);
        }
    }

    template <typename Iter> inline void insert(Iter begin, Iter end) {
        Iter citbeg = begin;
        Iter citend = begin;
        reserve(end - begin + _num_filled);
        for (; begin != end; ++begin) {
            if (try_insert_mainbucket(*begin) == static_cast<size_type>(INACTIVE)) {
                std::swap(*begin, *citend++);
            }
        }

        for (; citbeg != citend; ++citbeg) {
            auto& key = *citbeg;
            const auto bucket = find_or_allocate(key);
            if (_pairs[bucket].second == INACTIVE) {
                new_key(key, bucket);
            }
        }
    }

    template <typename Iter> inline void insert_unique(Iter begin, Iter end) {
        reserve(end - begin + _num_filled);
        for (; begin != end; ++begin) {
            insert_unique(*begin);
        }
    }

    /// Same as above, but contains(key) MUST be false
    size_type insert_unique(const KeyT& key) {
        check_expand_need();
        auto bucket = find_unique_bucket(key);
        new_key(key, bucket);
        return bucket;
    }

    size_type insert_unique(KeyT&& key) {
        check_expand_need();
        auto bucket = find_unique_bucket(key);
        new_key(std::move(key), bucket);
        return bucket;
    }

    // not
    template <class... Args> inline std::pair<iterator, bool> emplace(Args&&... args) {
        return insert(std::forward<Args>(args)...);
    }

    // no any optimize for position
    template <class... Args> iterator emplace_hint(const_iterator position, Args&&... args) {
        static_cast<void>(position); // unused parameter
        return insert(std::forward<Args>(args)...).first;
    }
    std::pair<iterator, bool> try_emplace(const value_type& k) { return insert(k); }
    template <class... Args> inline std::pair<iterator, bool> emplace_unique(Args&&... args) {
        return insert_unique(std::forward<Args>(args)...);
    }

    size_type try_insert_mainbucket(const KeyT& key) {
        auto bucket = hash_bucket(key) & _mask;
        auto next_bucket = _pairs[bucket].second;
        if (next_bucket == INACTIVE) {
            new_key(key, bucket);
            return bucket;
        } else if (_eq(key, _pairs[bucket].first))
            return bucket;

        return INACTIVE;
    }

    void insert_or_assign(const KeyT& key) {
        check_expand_need();
        const auto bucket = find_or_allocate(key);
        // Check if inserting a new value rather than overwriting an old entry
        if (_pairs[bucket].second == INACTIVE) {
            new_key(key, bucket);
        } else {
            _pairs[bucket].second = bucket;
        }
    }

    template <typename T> inline void new_key(const T& key, size_type bucket) {
        if (!is_trivial_key<KeyT>::value)
            new (_pairs + bucket) PairT(key, bucket);
        else {
            _pairs[bucket].first = key;
            _pairs[bucket].second = bucket;
        }
        _num_filled++;
        _bitmask[bucket / MASK_BIT] &= static_cast<uint8_t>(~static_cast<uint8_t>(1 << (bucket % MASK_BIT)));
    }

    template <typename T> inline void new_key(T&& key, size_type bucket) {
        if (!is_trivial_key<KeyT>::value)
            new (_pairs + bucket) PairT(std::forward<T>(key), bucket);
        else {
            _pairs[bucket].first = key;
            _pairs[bucket].second = bucket;
        }
        _num_filled++;
        _bitmask[bucket / MASK_BIT] &= static_cast<uint8_t>(~static_cast<uint8_t>(1 << (bucket % MASK_BIT)));
    }

    void clear_bucket(size_type bucket) {
        if (need_explicit_dtor())
            _pairs[bucket].~PairT();
        _pairs[bucket].second = INACTIVE;
        _num_filled--;
        _bitmask[bucket / MASK_BIT] |= 1 << (bucket % MASK_BIT);
    }

    // -------------------------------------------------------
    /// Erase an element from the hash table.
    /// return 0 if element was not found
    size_type erase(const KeyT& key) {
        const auto bucket = erase_key(key);
        if (bucket == static_cast<size_type>(INACTIVE))
            return 0;

        clear_bucket(bucket);
        return 1;
    }

    iterator erase(const_iterator cit) {
        iterator it(cit);
        return erase(it);
    }

    iterator erase(iterator it) {
        const auto bucket = erase_bucket(it._bucket);
        // move last bucket to current
        clear_bucket(bucket);

        it.erase(bucket);
        // erase from main bucket, return main bucket as next
        return (bucket == it._bucket) ? it.next() : it;
    }

    void _erase(const_iterator it) {
        const auto bucket = erase_bucket(it._bucket);
        clear_bucket(bucket);
    }

    static constexpr bool need_explicit_dtor() {
#if __cplusplus > 201103L || _MSC_VER > 1600 || __clang__
        return !(std::is_trivially_destructible<KeyT>::value);
#else
        return !(is_trivial_key<KeyT>::value);
#endif
    }

    void clearkv() {
        for (size_type bucket = 0; _num_filled > 0; ++bucket) {
            if (_pairs[bucket].second != INACTIVE)
                clear_bucket(bucket);
        }
    }

    template <typename Con> bool operator==(const Con& rhs) const {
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

    void merge(HashSet& rhs) {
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

    /// Remove all elements, keeping full capacity.
    void clear() {
        if (need_explicit_dtor())
            clearkv();
        else if (_num_buckets > 0) {
            memset(static_cast<void*>(_pairs), static_cast<int>(INACTIVE), sizeof(_pairs[0]) * _num_buckets);
            memset(_bitmask, static_cast<int>(INACTIVE), _num_buckets / 8);
        }
        _last = 0;
        _num_filled = 0;
    }

    void shrink_to_fit() { rehash(_num_filled); }

    /// Make room for this many elements
    bool reserve(uint64_t num_elems) {
        const uint64_t required_buckets = num_elems * _mlf >> 27;
        if (EMH_LIKELY(required_buckets < _num_buckets))
            return false;

        rehash(required_buckets + 2);
        return true;
    }

private:
    void rehash(uint64_t required_buckets) {
        if (required_buckets < _num_filled)
            return;

        uint64_t buckets = _num_filled > 65536 ? (1u << 16) : 8u;
        while (buckets < required_buckets) {
            buckets *= 2;
        }

        const auto num_buckets = static_cast<size_type>(buckets);

        _mask = num_buckets - 1;
#if EMH_HIGH_LOAD
        if (num_buckets % 64 == 0)
            num_buckets += num_buckets / 8;
#endif

        const auto num_byte = num_buckets / 8;
        auto new_pairs = alloc_bucket(num_buckets);
        auto old_num_filled = _num_filled;
        auto old_pairs = _pairs;
        auto old_num_buckets = _num_buckets;

        _num_filled = 0;
        _num_buckets = num_buckets;
        _last = 0;

        if (bInCacheLine && std::is_trivially_copyable<KeyT>::value)
            memset(static_cast<void*>(new_pairs), static_cast<int>(INACTIVE), sizeof(_pairs[0]) * num_buckets);
        else
            for (size_type bucket = 0; bucket < num_buckets; bucket++)
                new_pairs[bucket].second = INACTIVE;
        // Only init bucket field (.second) of tail sentinels for non-trivially-copyable types
        if (std::is_trivially_copyable<KeyT>::value)
            memset(static_cast<void*>(new_pairs + num_buckets), 0, sizeof(PairT) * 2);
        else
            new_pairs[num_buckets].second = new_pairs[num_buckets + 1].second = 0;

        // set bit mask
        _bitmask = decltype(_bitmask)(new_pairs + 2 + num_buckets);
        memset(_bitmask, static_cast<int>(INACTIVE), num_byte);
        memset(reinterpret_cast<char*>(_bitmask) + num_byte, 0, sizeof(size_t));

        _pairs = new_pairs;
        for (size_type src_bucket = 0; _num_filled < old_num_filled; src_bucket++) {
            auto&& opair = old_pairs[src_bucket];
            if (opair.second == INACTIVE)
                continue;

            const auto bucket = find_unique_bucket(opair.first);
            new_key(std::move(opair.first), bucket);
            if (need_explicit_dtor())
                opair.first.~KeyT();
        }

#if EMH_REHASH_LOG
        if (_num_filled > EMH_REHASH_LOG) {
            const auto mbucket = bucket_main();
            char buff[255] = {0};
            snprintf(buff, sizeof(buff), "    _num_filled/type/sizeof/coll|load_factor = %u/%s/%zd/%.2lf%%|%.2f",
                     _num_filled, typeid(value_type).name(), sizeof(PairT), 100. - 100.0 * mbucket / _num_filled,
                     load_factor());
#ifdef EMH_LOG
            static size_type ihashs = 0;
            EMH_LOG() << "|rhash_nums = " << ihashs++ << "|" << __FUNCTION__ << "|" << buff << std::endl;
#else
            puts(buff);
#endif
        }
#endif

        dealloc_bucket(old_pairs, old_num_buckets);
        assert(old_num_filled == _num_filled);
    }

private:
    // Can we fit another element?
    inline bool check_expand_need() { return reserve(_num_filled); }

    size_type erase_key(const KeyT& key) {
        const auto bucket = hash_bucket(key) & _mask;
        auto next_bucket = _pairs[bucket].second;
        if (next_bucket == INACTIVE)
            return INACTIVE;

        const auto eqkey = _eq(key, _pairs[bucket].first);
        if (next_bucket == bucket) {
            return eqkey ? bucket : INACTIVE;
        } else if (eqkey) {
            const auto nbucket = _pairs[next_bucket].second;
            if (is_trivial_key<KeyT>::value)
                _pairs[bucket].first = _pairs[next_bucket].first;
            else
                std::swap(_pairs[bucket].first, _pairs[next_bucket].first);
            _pairs[bucket].second = (nbucket == next_bucket) ? bucket : nbucket;
            return next_bucket;
        } /* else if (EMH_UNLIKELY(bucket != hash_bucket(_pairs[bucket].first)) & _mask)
             return INACTIVE;
 **/
        auto prev_bucket = bucket;
        while (true) {
            const auto nbucket = _pairs[next_bucket].second;
            if (_eq(key, _pairs[next_bucket].first)) {
                _pairs[prev_bucket].second = (nbucket == next_bucket) ? prev_bucket : nbucket;
                return next_bucket;
            }

            if (nbucket == next_bucket)
                break;
            prev_bucket = next_bucket;
            next_bucket = nbucket;
        }

        return INACTIVE;
    }

    size_type erase_bucket(const size_type bucket) {
        const auto next_bucket = _pairs[bucket].second;
        const auto main_bucket = hash_bucket(_pairs[bucket].first) & _mask;
        if (bucket == main_bucket) {
            if (bucket != next_bucket) {
                const auto nbucket = _pairs[next_bucket].second;
                if (is_trivial_key<KeyT>::value)
                    _pairs[bucket].first = _pairs[next_bucket].first;
                else
                    std::swap(_pairs[bucket].first, _pairs[next_bucket].first);
                _pairs[bucket].second = (nbucket == next_bucket) ? bucket : nbucket;
            }
            return next_bucket;
        }

        const auto prev_bucket = find_prev_bucket(main_bucket, bucket);
        _pairs[prev_bucket].second = (bucket == next_bucket) ? prev_bucket : next_bucket;
        return bucket;
    }

    // Find the bucket with this key, or return bucket size
    size_type find_filled_bucket(const KeyT& key) const {
        if (_num_buckets == 0)
            return _num_buckets;
        const auto bucket = hash_bucket(key) & _mask;
        auto next_bucket = _pairs[bucket].second;
        const auto& bucket_key = _pairs[bucket].first;
        if (next_bucket == INACTIVE)
            return _num_buckets;
        else if (_eq(key, bucket_key))
            return bucket;
        else if (next_bucket == bucket)
            return _num_buckets;

        while (true) {
            if (_eq(key, _pairs[next_bucket].first))
                return next_bucket;

            const auto nbucket = _pairs[next_bucket].second;
            if (nbucket == next_bucket)
                break;
            next_bucket = nbucket;
        }

        return _num_buckets;
    }

    // kick out bucket and find empty to occupy
    // it will break the original link and relink again.
    // before: main_bucket-->prev_bucket --> bucket   --> next_bucket
    // after : main_bucket-->prev_bucket --> (removed)--> new_bucket--> next_bucket
    size_type kickout_bucket(const size_type main_bucket, const size_type bucket) {
        const auto next_bucket = _pairs[bucket].second;
        const auto new_bucket = find_empty_bucket(next_bucket);
        const auto prev_bucket = find_prev_bucket(main_bucket, bucket);
        new (_pairs + new_bucket) PairT(std::move(_pairs[bucket]));

        _bitmask[new_bucket / MASK_BIT] &= static_cast<uint8_t>(~static_cast<uint8_t>(1 << (new_bucket % MASK_BIT)));

        _pairs[prev_bucket].second = new_bucket;
        if (next_bucket == bucket)
            _pairs[new_bucket].second = new_bucket;
        if (need_explicit_dtor())
            _pairs[bucket].~PairT();
        _pairs[bucket].second = INACTIVE;
        return bucket;
    }

    /*
    ** inserts a new key into a hash table; first, check whether key's main
    ** bucket/position is free. If not, check whether colliding node/bucket is in its main
    ** position or not: if it is not, move colliding bucket to an empty place and
    ** put new key in its main position; otherwise (colliding bucket is in its main
    ** position), new key goes to an empty position.
    */
    size_type find_or_allocate(const KeyT& key) {
        const auto bucket = hash_bucket(key) & _mask;
        const auto& bucket_key = _pairs[bucket].first;
        auto next_bucket = _pairs[bucket].second;
        if (next_bucket == INACTIVE || _eq(key, bucket_key))
            return bucket;

        // check current bucket_key is in main bucket or not
        const auto main_bucket = hash_bucket(bucket_key) & _mask;
        if (main_bucket != bucket)
            return kickout_bucket(main_bucket, bucket);
        else if (next_bucket == bucket)
            return _pairs[next_bucket].second = find_empty_bucket(next_bucket);

        // find next linked bucket and check key
        while (true) {
            if (_eq(key, _pairs[next_bucket].first)) {
#if EMH_LRU_SET
                std::swap(_pairs[bucket].first, _pairs[next_bucket].first);
                return bucket;
#else
                return next_bucket;
#endif
            }

            const auto nbucket = _pairs[next_bucket].second;
            if (nbucket == next_bucket)
                break;
            next_bucket = nbucket;
        }

        // find a new empty and link it to tail
        const auto new_bucket = find_empty_bucket(bucket);
        return _pairs[next_bucket].second = new_bucket;
    }

    // key is not in this map. Find a place to put it.
    size_type find_empty_simple(size_type bucket_from) const noexcept {
        if (_pairs[++bucket_from].second == INACTIVE)
            return bucket_from;
        if (_pairs[++bucket_from].second == INACTIVE)
            return bucket_from;

        // fibonacci probing: 1, 2, 3, 5, 8, 13, 21 ...
        for (size_type last = 2, slot = 2;; slot += ++last) {
            const auto bucket1 = (bucket_from + slot) & _mask;
            if (_pairs[bucket1].second == INACTIVE)
                return bucket1;

            const auto bucket2 = bucket1 + 1;
            if (_pairs[bucket2].second == INACTIVE)
                return bucket2;
            else if (last > 3) {
                const auto next = (bucket1 + _num_filled) & _mask;
                const auto bucket3 = next;
                if (_pairs[bucket3].second == INACTIVE)
                    return bucket3;

                const auto bucket4 = next + 1;
                if (_pairs[bucket4].second == INACTIVE)
                    return bucket4;
            }
        }
    }

    // key is not in this map. Find a place to put it.
    size_type find_empty_bucket(const size_type bucket_from) {
        const auto boset = bucket_from % 8;
        auto* const start = reinterpret_cast<uint8_t*>(_bitmask) + bucket_from / 8;

#if EMH_X86
        size_t bmask;
        memcpy(&bmask, start, sizeof(bmask));
        bmask >>= boset;
#else
        size_t bmask;
        memcpy(&bmask, start + 0, sizeof(bmask));
        bmask >>= boset;
#endif

        if (EMH_LIKELY(bmask != 0)) {
            const auto offset = CTZ(bmask);
            return bucket_from + offset;
        }

        const auto qmask = _mask / SIZE_BIT;
        for (size_t i = 2;; i++) {
            const auto bmask2 = *(reinterpret_cast<size_t*>(_bitmask) + _last);
            if (bmask2 != 0)
                return _last * SIZE_BIT + CTZ(bmask2);

            const auto step = (bucket_from + i * SIZE_BIT) & qmask;
            const auto bmask3 = *(reinterpret_cast<size_t*>(_bitmask) + step);
            if (bmask3 != 0)
                return static_cast<size_type>(step * SIZE_BIT + CTZ(bmask3));
            _last = (_last + 1) & qmask;
        }
        return 0;
    }

    size_type find_last_bucket(size_type main_bucket) const {
        auto next_bucket = _pairs[main_bucket].second;
        if (next_bucket == main_bucket)
            return main_bucket;

        while (true) {
            const auto nbucket = _pairs[next_bucket].second;
            if (nbucket == next_bucket)
                return next_bucket;
            next_bucket = nbucket;
        }
    }

    size_type find_prev_bucket(size_type main_bucket, const size_type bucket) const {
        auto next_bucket = _pairs[main_bucket].second;
        if (next_bucket == bucket)
            return main_bucket;

        while (true) {
            const auto nbucket = _pairs[next_bucket].second;
            if (nbucket == bucket)
                return next_bucket;
            next_bucket = nbucket;
        }
    }

    size_type find_unique_bucket(const KeyT& key) {
        const auto bucket = hash_bucket(key) & _mask;
        auto next_bucket = _pairs[bucket].second;
        if (next_bucket == INACTIVE)
            return bucket;

        // check current bucket_key is in main bucket or not
        const auto main_bucket = hash_bucket(_pairs[bucket].first) & _mask;
        if (main_bucket != bucket)
            return kickout_bucket(main_bucket, bucket);
        else if (next_bucket != bucket)
            next_bucket = find_last_bucket(next_bucket);

        // find a new empty and link it to tail
        return _pairs[next_bucket].second = find_empty_bucket(next_bucket);
    }

    const static uint64_t KC = UINT64_C(11400714819323198485);
    inline uint64_t hash64(uint64_t key) {
#if __SIZEOF_INT128__
        __uint128_t r = key;
        r *= KC;
        return static_cast<uint64_t>(r >> 64) + static_cast<uint64_t>(r);
#elif _WIN64
        uint64_t high;
        return _umul128(key, KC, &high) + high;
#elif 0 // alternate: mul-hash
        uint64_t const r = key * UINT64_C(0xca4bcaa75ec3f625);
        return (r >> 32) + r;
#elif 0 // alternate: MurmurHash3Mixer
        // MurmurHash3Mixer
        uint64_t h = key;
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccd;
        h ^= h >> 33;
        h *= 0xc4ceb9fe1a85ec53;
        h ^= h >> 33;
        return h;
#elif 0 // alternate: splitmix64
        uint64_t x = key;
        x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
        x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
        x = x ^ (x >> 31);
        return x;
#endif
    }

    template <typename K> inline size_type hash_bucket(const K& key) const {
        if constexpr (std::is_integral<K>::value) {
#ifdef EMH_INT_HASH
            return static_cast<size_type>(hash64(key));
#elif EMH_IDENTITY_HASH
            return key + (key >> (sizeof(K) * 4));
#elif EMH_WYHASH64
            return static_cast<size_type>(wyhash64(key, KC));
#else
            return static_cast<size_type>(_hasher(key));
#endif
        } else if constexpr (std::is_same<K, std::string>::value) {
            EMH_MSAN_UNPOISON(&key, sizeof(key));
            EMH_MSAN_UNPOISON(key.data(), key.size());
#ifdef WYHASH_LITTLE_ENDIAN
            return static_cast<size_type>(wyhash(key.data(), key.size(), key.size()));
#else
            return static_cast<size_type>(_hasher(key));
#endif
        } else {
#ifdef EMH_INT_HASH
            return static_cast<size_type>(_hasher(key) * 11400714819323198485ull);
#else
            return static_cast<size_type>(_hasher(key));
#endif
        }
    }

private:
    // the first cache line packed
    PairT* _pairs;
    uint8_t* _bitmask;
    EMH_NO_UNIQUE_ADDRESS HashT _hasher;
    EMH_NO_UNIQUE_ADDRESS EqT _eq;
    EMH_NO_UNIQUE_ADDRESS PairAlloc _alloc;
    uint32_t _mlf;
    size_type _last;
    size_type _num_buckets;
    size_type _mask;

    size_type _num_filled;
};
} // namespace emhash4
#if __cplusplus >= 201103L
template <class Key, typename Hash = std::hash<Key>, typename Alloc = std::allocator<Key>>
using em_hash_set = emhash4::HashSet<Key, Hash, std::equal_to<Key>, Alloc>;
#endif
