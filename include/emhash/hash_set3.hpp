// File revision: 1.2.4 (not the emhash library release version; see VERSION)
// https://github.com/ktprime/emhash/blob/master/hash_set3.hpp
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

// From
// NUMBER OF PROBES / LOOKUP       Successful            Unsuccessful
// Quadratic collision resolution   1 - ln(1-L) - L/2    1/(1-L) - L - ln(1-L)
// Linear collision resolution     [1+1/(1-L)]/2         [1+1/(1-L)2]/2
//
// -- enlarge_factor --           0.10  0.50  0.60  0.75  0.80  0.90  0.99
// QUADRATIC COLLISION RES.
//    probes/successful lookup    1.05  1.44  1.62  2.01  2.21  2.85  5.11
//    probes/unsuccessful lookup  1.11  2.19  2.82  4.64  5.81  11.4  103.6
// LINEAR COLLISION RES.
//    probes/successful lookup    1.06  1.5   1.75  2.5   3.0   5.5   50.5
//    probes/unsuccessful lookup  1.12  2.5   3.6   8.5   13.0  50.0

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
#include <algorithm>
#include <memory>
#include <new>

#ifdef EMH_KEY
#undef EMH_BUCKET
#undef EMH_KEY
#undef NEW_KEY
#endif

// #define next_coll_bucket(bucket)  ((bucket + 1) & _main_mask + _bucket)
#if EMH_HASH
#define hash_main_bucket(key) static_cast<size_type>(_hasher(key) & _main_mask)
#define hash_coll_bucket(key) ((hash_inter(key) & _coll_mask) + _mains_buckets)
#define next_coll_bucket(bucket) ((bucket) & _coll_mask) + _mains_buckets
#else
#define hash_main_bucket(key) static_cast<size_type>(hash_inter(key) & _main_mask)
#define hash_coll_bucket(key) ((_hasher(key) & _coll_mask) + _mains_buckets)
#define next_coll_bucket(bucket) ((bucket) & _coll_mask) + _mains_buckets
#endif

// Ensure cache line size is at least 32 bytes
#if EMH_CACHE_LINE_SIZE < 32
#undef EMH_CACHE_LINE_SIZE
#define EMH_CACHE_LINE_SIZE 64
#endif

#define EMH_KEY(p, n) p[n].key()
#define EMH_BUCKET(p, n) p[n].second

namespace emhash3 {

// std::is_trivial is deprecated in C++26 (P3242R1); this is its exact definition.
template <typename T>
struct is_trivial_key : std::integral_constant<bool, std::is_trivially_default_constructible<T>::value &&
                                                         std::is_trivially_copyable<T>::value> {};

/// A cache-friendly hash table with open addressing, linear probing and power-of-two capacity
template <typename KeyT, typename HashT = std::hash<KeyT>, typename EqT = std::equal_to<KeyT>,
          typename AllocT = std::allocator<KeyT>>
class HashSet {
public:
#if EMH_SIZE_TYPE_BIT == 64
    using size_type = uint64_t;
    constexpr static size_type INACTIVE = ~size_type(0);
#elif EMH_SIZE_TYPE_BIT == 16
    using size_type = uint16_t;
    constexpr static size_type INACTIVE = ~size_type(0);
#else
    using size_type = uint32_t;
    constexpr static size_type INACTIVE = ~size_type(0);
#endif

    using key_type = KeyT;
    using value_type = KeyT;
    using reference = KeyT&;
    using const_reference = const KeyT&;
    using allocator_type = AllocT;

private:
    using htype = HashSet<KeyT, HashT, EqT, AllocT>;

    // Bucket storage keeps the key outside the metadata object's lifetime: the
    // key is constructed in place only while the bucket is live. With a
    // std::pair<KeyT, size_type> bucket array the key of every empty bucket is
    // never constructed, and optimizing compilers may treat writes to the
    // metadata member as dead stores (-flifetime-dse), silently losing entries
    // for non-trivial keys.
    struct PairT {
        size_type second;
        union {
            alignas(KeyT) unsigned char first[sizeof(KeyT)];
        };

        KeyT& key() { return *std::launder(reinterpret_cast<KeyT*>(first)); }
        const KeyT& key() const { return *std::launder(reinterpret_cast<const KeyT*>(first)); }
    };

    using PairAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<PairT>;
    using PairAllocTraits = std::allocator_traits<PairAlloc>;

public:
    class iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using difference_type = size_type;
        using value_type = KeyT;
        using pointer = value_type*;
        using reference = value_type&;

        iterator() {}
        iterator(htype* hash_set, size_type bucket) : _set(hash_set), _bucket(bucket) {}

        iterator& operator++() {
            goto_next_element();
            return *this;
        }

        iterator operator++(int) {
            auto old_index = _bucket;
            goto_next_element();
            return {_set, old_index};
        }

        reference operator*() const { return _set->EMH_KEY(_pairs, _bucket); }

        pointer operator->() const { return &(_set->EMH_KEY(_pairs, _bucket)); }

        bool operator==(const iterator& rhs) const { return _bucket == rhs._bucket; }

        bool operator!=(const iterator& rhs) const { return _bucket != rhs._bucket; }

        size_type bucket() const { return _bucket; }

    private:
        void goto_next_element() {
            do {
                _bucket++;
            } while (_set->EMH_BUCKET(_pairs, _bucket) == INACTIVE ||
                     (_bucket < _set->_mains_buckets && _set->EMH_BUCKET(_pairs, _bucket) % 2 == 0));
        }

    public:
        htype* _set;
        size_type _bucket;
    };

    class const_iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using difference_type = size_t;
        using value_type = const KeyT;
        using pointer = value_type*;
        using reference = value_type&;

        const_iterator() {}
        const_iterator(iterator proto) : _set(proto._set), _bucket(proto._bucket) {}
        const_iterator(const htype* hash_set, size_type bucket) : _set(hash_set), _bucket(bucket) {}

        const_iterator& operator++() {
            goto_next_element();
            return *this;
        }

        const_iterator operator++(int) {
            auto old_index = _bucket;
            goto_next_element();
            return {_set, old_index};
        }

        reference operator*() const { return _set->EMH_KEY(_pairs, _bucket); }

        pointer operator->() const { return &(_set->EMH_KEY(_pairs, _bucket)); }

        bool operator==(const const_iterator& rhs) const { return _bucket == rhs._bucket; }

        bool operator!=(const const_iterator& rhs) const { return _bucket != rhs._bucket; }

        size_type bucket() const { return _bucket; }

    private:
        void goto_next_element() {
            do {
                _bucket++;
            } while (_set->EMH_BUCKET(_pairs, _bucket) == INACTIVE ||
                     (_bucket < _set->_mains_buckets && _set->EMH_BUCKET(_pairs, _bucket) % 2 == 0));
        }

    public:
        const htype* _set;
        size_type _bucket;
    };

    // ------------------------------------------------------------------------

    PairT* alloc_bucket(size_type num_buckets) { return PairAllocTraits::allocate(_alloc, num_buckets); }

    void dealloc_bucket(PairT* ptr, size_type num_buckets) {
        if (ptr)
            PairAllocTraits::deallocate(_alloc, ptr, num_buckets);
    }

    static void construct_key(PairT* pairs, size_type bucket, const KeyT& key) {
        new (static_cast<void*>(pairs[bucket].first)) KeyT(key);
    }

    static void construct_key(PairT* pairs, size_type bucket, KeyT&& key) {
        new (static_cast<void*>(pairs[bucket].first)) KeyT(std::move(key));
    }

    static void destroy_key(PairT* pairs, size_type bucket) { pairs[bucket].key().~KeyT(); }

    // Start the (trivial) lifetime of every bucket before its metadata is written.
    static void start_bucket_lifetimes(PairT* pairs, size_type count) {
        for (size_type bucket = 0; bucket < count; ++bucket)
            new (static_cast<void*>(pairs + bucket)) PairT;
    }

    void init() {
        _colls_buckets = 0;
        _mains_buckets = 0;
        _total_buckets = 0;

        _num_colls = 0;
        _num_mains = 0;
        _main_mask = 0;
        _coll_mask = 0;
        _pairs = nullptr;
        max_load_factor(0.9f);
    }

    allocator_type get_allocator() const { return allocator_type(_alloc); }

    explicit HashSet(size_type bucket = 4, const HashT& hash = HashT(), const EqT& eq = EqT(),
                     const AllocT& alloc = AllocT())
        : _alloc(alloc) {
        init();
        _hasher = hash;
        _eq = eq;
        reserve(bucket);
    }

    explicit HashSet(const AllocT& alloc) : _alloc(alloc) {
        init();
        reserve(4);
    }

    HashSet(const HashSet& other)
        : _hasher(other._hasher), _eq(other._eq),
          _alloc(PairAllocTraits::select_on_container_copy_construction(other._alloc)) {
        init_empty();
        copy_from(other);
    }

    HashSet(const HashSet& other, const AllocT& alloc)
        : _hasher(other._hasher), _eq(other._eq), _alloc(alloc) {
        init_empty();
        copy_from(other);
    }

    void clone(const HashSet& other) {
        _hasher = other._hasher;
        _mlf = other._mlf;
        _main_mask = other._main_mask;
        _coll_mask = other._coll_mask;

        _colls_buckets = other._colls_buckets;
        _mains_buckets = other._mains_buckets;
        _total_buckets = other._total_buckets;

        _num_colls = 0;
        _num_mains = 0;

        start_bucket_lifetimes(_pairs, static_cast<size_type>(_total_buckets + 2));
        if (std::is_trivially_copyable<KeyT>::value) {
            memcpy(static_cast<void*>(_pairs), other._pairs, _total_buckets * sizeof(PairT));
            _num_colls = other._num_colls;
            _num_mains = other._num_mains;
        } else {
            auto old_pairs = other._pairs;
            // Mark every bucket empty before constructing keys so a throwing
            // copy never leaves a slot marked occupied.
            for (size_type bucket = 0; bucket < _total_buckets; bucket++)
                EMH_BUCKET(_pairs, bucket) = INACTIVE;

            for (size_type bucket = 0; bucket < _total_buckets; bucket++) {
                const auto next_bucket = EMH_BUCKET(old_pairs, bucket);
                if (next_bucket == INACTIVE)
                    continue;
                // Main buckets carry a live key only when their counter is odd.
                if (bucket < _mains_buckets && next_bucket % 2 == 0) {
                    EMH_BUCKET(_pairs, bucket) = next_bucket;
                    continue;
                }
                construct_key(_pairs, bucket, EMH_KEY(old_pairs, bucket));
                EMH_BUCKET(_pairs, bucket) = next_bucket;
                if (bucket < _mains_buckets)
                    ++_num_mains;
                else
                    ++_num_colls;
            }
        }
        EMH_BUCKET(_pairs, _total_buckets) = 1;
    }

    HashSet(HashSet&& other) noexcept(std::is_nothrow_move_constructible<PairAlloc>::value &&
                                      std::is_nothrow_move_constructible<HashT>::value &&
                                      std::is_nothrow_move_constructible<EqT>::value)
        : _hasher(std::move(other._hasher)), _eq(std::move(other._eq)), _alloc(std::move(other._alloc)) {
        _mlf = other._mlf;
        steal_storage_from(other);
    }

    HashSet(HashSet&& other, const AllocT& alloc)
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

    HashSet(std::initializer_list<key_type> il, size_type n = 8, const HashT& hash = HashT(), const EqT& eq = EqT(),
            const AllocT& alloc = AllocT())
        : _alloc(alloc) {
        static_cast<void>(n); // unused parameter
        init();
        _hasher = hash;
        _eq = eq;
        reserve(static_cast<size_type>(il.size()));
        for (auto begin = il.begin(); begin != il.end(); ++begin)
            insert(*begin);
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
        if (!std::is_trivially_destructible<KeyT>::value)
            clearkv();

        dealloc_bucket(_pairs, _total_buckets > 0 ? 2 + _total_buckets : 0);
    }

    void swap(HashSet& other) noexcept {
        std::swap(_hasher, other._hasher);
        std::swap(_eq, other._eq);
        std::swap(_mlf, other._mlf);
        std::swap(_main_mask, other._main_mask);
        std::swap(_coll_mask, other._coll_mask);

        std::swap(_mains_buckets, other._mains_buckets);
        std::swap(_colls_buckets, other._colls_buckets);
        std::swap(_total_buckets, other._total_buckets);

        std::swap(_num_colls, other._num_colls);
        std::swap(_num_mains, other._num_mains);
        std::swap(_pairs, other._pairs);
        std::swap(_alloc, other._alloc);
    }

    // -------------------------------------------------------------

    iterator begin() {
        if (empty())
            return {this, _total_buckets};
        size_type bucket = 0;
        while (EMH_BUCKET(_pairs, bucket) == INACTIVE ||
               (bucket < _mains_buckets && EMH_BUCKET(_pairs, bucket) % 2 == 0)) {
            ++bucket;
        }
        return {this, bucket};
    }

    const_iterator cbegin() const {
        if (empty())
            return {this, _total_buckets};
        size_type bucket = 0;
        while (EMH_BUCKET(_pairs, bucket) == INACTIVE ||
               (bucket < _mains_buckets && EMH_BUCKET(_pairs, bucket) % 2 == 0)) {
            ++bucket;
        }
        return {this, bucket};
    }

    const_iterator begin() const { return cbegin(); }

    iterator end() { return {this, _total_buckets}; }

    const_iterator cend() const { return {this, _total_buckets}; }

    const_iterator end() const { return cend(); }

    size_type size() const { return _num_colls + _num_mains; }

    bool empty() const { return size() == 0; }

    // Returns the number of buckets.
    size_type bucket_count() const { return _mains_buckets; }

    /// Returns average number of elements per bucket.
    float load_factor() const { return _total_buckets ? (static_cast<float>(size())) / _total_buckets : 0.0f; }

    const HashT& hash_function() const { return _hasher; }

    const EqT& key_eq() const { return _eq; }

    constexpr float max_load_factor() const { return static_cast<float>(1 << 13) / _mlf; }

    void max_load_factor(float value) {
        if (value < 0.99f && value > 0.2f)
            _mlf = static_cast<uint32_t>((1 << 13) / value);
    }

    constexpr uint64_t max_size() const { return (1ull << (sizeof(_total_buckets) * 8 - 1)); }
    constexpr uint64_t max_bucket_count() const { return max_size(); }

    // Returns the bucket number where the element with key k is located.
    size_type bucket(const KeyT& key) const { return hash_main_bucket(key); }

    // Returns the number of elements in bucket n.
    size_type bucket_size(const size_type bucket) const {
        assert(bucket < _mains_buckets);
        return (EMH_BUCKET(_pairs, bucket) + 1) / 2;
    }

#ifdef EMH_STATIS
    size_type get_main_bucket(const size_type bucket) const {
        auto next_bucket = EMH_BUCKET(_pairs, bucket);
        if (next_bucket == INACTIVE)
            return INACTIVE;

        const auto& bucket_key = EMH_KEY(_pairs, bucket);
        const auto main_bucket = hash_coll_bucket(bucket_key);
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
        auto next_bucket = EMH_BUCKET(_pairs, bucket);
        if (next_bucket == INACTIVE)
            return -1;

        const auto& bucket_key = EMH_KEY(_pairs, bucket);
        const auto main_bucket = hash_coll_bucket(bucket_key);
        if (main_bucket != bucket)
            return 0;
        else if (next_bucket == bucket)
            return 1;

        steps[get_cache_info(bucket, next_bucket) % slots]++;
        uint32_t ibucket_size = 2;
        // find a new empty and linked it to tail
        while (true) {
            const auto nbucket = EMH_BUCKET(_pairs, next_bucket);
            if (nbucket == next_bucket)
                break;

            steps[get_cache_info(nbucket, next_bucket) % slots]++;
            ibucket_size++;
            next_bucket = nbucket;
        }
        return ibucket_size;
    }

    void dump_statics() const {
        uint32_t buckets[129] = {0};
        uint32_t steps[129] = {0};
        for (uint32_t bucket = 0; bucket < _colls_buckets; ++bucket) {
            auto bsize = get_bucket_info(bucket, steps, 128);
            if (bsize > 0)
                buckets[bsize]++;
        }

        uint32_t sumb = 0, collision = 0, sumc = 0, finds = 0, sumn = 0;
        puts("============== buckets size ration =========");
        for (uint32_t i = 0; i < sizeof(buckets) / sizeof(buckets[0]); i++) {
            const auto bucketsi = buckets[i];
            if (bucketsi == 0)
                continue;
            sumb += bucketsi;
            sumn += bucketsi * i;
            collision += bucketsi * (i - 1);
            finds += bucketsi * i * (i + 1) / 2;
            printf("  %2u  %8u  %.2lf  %.2lf\n", i, bucketsi, bucketsi * 100.0 * i / _num_colls,
                   sumn * 100.0 / _num_colls);
        }

        puts("========== collision miss ration ===========");
        for (uint32_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
            sumc += steps[i];
            if (steps[i] <= 2)
                continue;
            printf("  %2u  %8u  %.2lf  %.2lf\n", i, steps[i], steps[i] * 100.0 / collision, sumc * 100.0 / collision);
        }

        if (sumb == 0)
            return;
        printf(
            "    _num_colls/bucket_size/packed collision/cache_miss/hit_find = %u/%.2lf/%zd/ %.2lf%%/%.2lf%%/%.2lf\n",
            _num_colls, _num_colls * 1.0 / sumb, sizeof(PairT), (collision * 100.0 / _num_colls),
            (collision - steps[0]) * 100.0 / _num_colls, finds * 1.0 / _num_colls);
        assert(sumn == _num_colls);
        assert(sumc == collision);
    }
#endif

    // ------------------------------------------------------------

    iterator find(const KeyT& key) { return {this, find_colls_bucket(key)}; }

    const_iterator find(const KeyT& key) const { return {this, find_colls_bucket(key)}; }

    bool contains(const KeyT& key) const { return find_colls_bucket(key) != _total_buckets; }

    size_type count(const KeyT& key) const { return find_colls_bucket(key) == _total_buckets ? 0 : 1; }

    /// Returns a pair consisting of an iterator to the inserted element
    /// (or to the element that prevented the insertion)
    /// and a bool denoting whether the insertion took place.
    std::pair<iterator, bool> insert(const KeyT& key) {
        check_expand_need();

        const auto main_bucket = hash_main_bucket(key);
        auto& bucket_size = EMH_BUCKET(_pairs, main_bucket);

        {
            if (bucket_size == INACTIVE) {
                new_key(key, main_bucket, main_bucket);
                return {{this, main_bucket}, true};
            } else if (_eq(key, EMH_KEY(_pairs, main_bucket)) && bucket_size % 2 > 0) {
                return {{this, main_bucket}, false};
            } else if (bucket_size % 2 == 0) {
                auto next_bucket = find_colls_bucket(key);
                if (next_bucket == _total_buckets) {
                    new_key(key, main_bucket, main_bucket);
                    return {{this, main_bucket}, true};
                } else {
                    return {{this, next_bucket}, false};
                }
            }
        }

        const auto bucket = find_or_allocate(key);
        auto next_bucket = EMH_BUCKET(_pairs, bucket);
        if (next_bucket == INACTIVE) {
            new_key(key, bucket, main_bucket);
            return {{this, bucket}, true};
        } else {
            return {{this, bucket}, false};
        }
    }

    void new_key(const KeyT& key, size_type bucket, size_type main_bucket) {
        auto& bucket_size = EMH_BUCKET(_pairs, main_bucket);
        if (bucket < _mains_buckets) {
            bucket_size += 1 + bucket_size % 2;
            EMH_BUCKET(_pairs, bucket) = bucket_size;
            construct_key(_pairs, bucket, key);
            _num_mains += 1;
        } else {
            bucket_size += 2;
            EMH_BUCKET(_pairs, bucket) = bucket;
            construct_key(_pairs, bucket, key);
            _num_colls += 1;
        }
    }

    void new_key(KeyT&& key, size_type bucket, size_type main_bucket) {
        auto& bucket_size = EMH_BUCKET(_pairs, main_bucket);
        if (bucket < _mains_buckets) {
            bucket_size += 1 + bucket_size % 2;
            EMH_BUCKET(_pairs, bucket) = bucket_size;
            construct_key(_pairs, bucket, std::move(key));
            _num_mains += 1;
        } else {
            bucket_size += 2;
            EMH_BUCKET(_pairs, bucket) = bucket;
            construct_key(_pairs, bucket, std::move(key));
            _num_colls += 1;
        }
    }

    void del_key(size_type bucket, const KeyT& key) {
        const auto main_bucket = hash_main_bucket(key);
        auto& bucket_size = EMH_BUCKET(_pairs, main_bucket);

        bucket_size -= 2;
        _num_colls -= 1;

        if (bucket_size == 0)
            bucket_size = INACTIVE;
        destroy_key(_pairs, bucket);
        EMH_BUCKET(_pairs, bucket) = INACTIVE;
    }

    void del_main(size_type main_bucket, size_type& bucket_size) {
        // assert (bucket_size % 2 > 0 && bucket_size != INACTIVE);
        // assert (main_bucket < _mains_buckets);
        bucket_size -= 1;
        _num_mains -= 1;

        if (bucket_size == 0)
            bucket_size = INACTIVE;
        destroy_key(_pairs, main_bucket);
    }

    void insert(std::initializer_list<value_type> ilist) {
        reserve(static_cast<size_type>(ilist.size()) + _num_colls);
        for (auto begin = ilist.begin(); begin != ilist.end(); ++begin) {
            insert(*begin);
        }
    }

    template <typename Iter> inline void insert(Iter begin, Iter end) {
        Iter citbeg = begin;
        Iter citend = begin;
        reserve(end - begin + _num_colls);
        for (; begin != end; ++begin) {
            if (try_insert_mainbucket(*begin) == static_cast<size_type>(INACTIVE)) {
                std::swap(*begin, *citend++);
            }
        }

        for (; citbeg != citend; ++citbeg) {
            auto& key = *citbeg;
            const auto bucket = find_or_allocate(key);
            if (EMH_BUCKET(_pairs, bucket) == INACTIVE)
                new_key(key, bucket, hash_main_bucket(key));
        }
    }

    template <typename Iter> inline void insert_unique(Iter begin, Iter end) {
        reserve(end - begin + _num_colls);
        for (; begin != end; ++begin) {
            insert_unique(*begin);
        }
    }

    /// Same as above, but contains(key) MUST be false
    size_type insert_unique(const KeyT& key) {
        check_expand_need();
        auto bucket = find_unique_bucket(key);
        new_key(key, bucket, hash_main_bucket(key));
        return static_cast<size_type>(bucket);
    }

    size_type insert_unique(KeyT&& key) {
        check_expand_need();
        auto bucket = find_unique_bucket(key);
        new_key(std::move(key), bucket, hash_main_bucket(key));
        return static_cast<size_type>(bucket);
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
    std::pair<iterator, bool> try_emplace(const key_type& k) { return insert(k); }
    template <class... Args> inline std::pair<iterator, bool> emplace_unique(Args&&... args) {
        return insert_unique(std::forward<Args>(args)...);
    }

    size_type try_insert_mainbucket(const KeyT& key) {
        const auto main_bucket = hash_main_bucket(key);
        auto& bucket_size = EMH_BUCKET(_pairs, main_bucket);
        if (bucket_size == INACTIVE) {
            new_key(key, main_bucket, main_bucket);
            return main_bucket;
        } else if (_eq(key, EMH_KEY(_pairs, main_bucket))) {
            if (bucket_size % 2 == 0)
                new_key(key, main_bucket, main_bucket);
            return main_bucket;
        } else if (bucket_size % 2 == 0) {
            auto next_bucket = find_colls_bucket(key);
            if (next_bucket == _total_buckets) {
                new_key(key, main_bucket, main_bucket);
                return main_bucket;
            } else {
                return next_bucket;
            }
        }

        const auto bucket = hash_coll_bucket(key);
        if (EMH_BUCKET(_pairs, bucket) == INACTIVE) {
            new_key(key, bucket, main_bucket);
            return static_cast<size_type>(bucket);
        }

        return INACTIVE;
    }

    // -------------------------------------------------------

    /// Erase an element from the hash table.
    size_type erase(const KeyT& key) {
        const auto main_bucket = hash_main_bucket(key);
        auto& bucket_size = EMH_BUCKET(_pairs, main_bucket);
        if (bucket_size == INACTIVE)
            return 0;

        const auto& bucket_key = EMH_KEY(_pairs, main_bucket);
        if (_eq(key, bucket_key) && bucket_size % 2 > 0) {
            del_main(main_bucket, bucket_size);
            return 1;
        } else if (bucket_size <= 1)
            return 0;

        const auto bucket = erase_key(key);
        if (bucket == INACTIVE)
            return 0;

        del_key(bucket, key);
        return 1;
    }

    iterator erase(const_iterator cit) {
        iterator it(this, cit._bucket);
        return erase(it);
    }

    /// Erase an element typedef an iterator.
    /// Returns an iterator to the next element (or end()).
    iterator erase(iterator it) {
        if (it._bucket < _mains_buckets) {
            auto& bucket_size = EMH_BUCKET(_pairs, it._bucket);
            del_main(it._bucket, bucket_size);
            if (empty())
                return end();
            return ++it;
        }

        const auto bucket = erase_bucket(it._bucket);
        del_key(bucket, EMH_KEY(_pairs, bucket));
        if (empty())
            return end();
        // erase from main bucket, return main bucket as next
        if (bucket == it._bucket)
            ++it;
        return it;
    }

    void clearkv() {
        for (size_type bucket = _mains_buckets; bucket < _total_buckets && _num_colls > 0; ++bucket) {
            auto& next_bucket = EMH_BUCKET(_pairs, bucket);
            if (next_bucket != INACTIVE) {
                destroy_key(_pairs, bucket);
                _num_colls -= 1;
                next_bucket = INACTIVE;
            }
        }

        for (size_type bucket = 0; bucket < _mains_buckets && _num_mains > 0; ++bucket) {
            auto& next_bucket = EMH_BUCKET(_pairs, bucket);
            if (next_bucket != INACTIVE && next_bucket % 2 > 0) {
                destroy_key(_pairs, bucket);
                _num_mains -= 1;
                next_bucket = INACTIVE;
            }
        }
        assert(_num_colls == 0 && _num_mains == 0);
    }

    /// Remove all elements, keeping full capacity.
    void clear() {
        if (size() > _mains_buckets / 2 && std::is_trivially_destructible<KeyT>::value)
            memset(static_cast<void*>(_pairs), -1, sizeof(_pairs[0]) * _total_buckets);
        else
            clearkv();

        _num_colls = _num_mains = 0;
    }

    /// Make room for this many elements
    bool reserve(uint64_t num_elems) {
        const auto required_buckets = num_elems * 10 / 8 + 2;
        if (EMH_LIKELY(required_buckets < _colls_buckets))
            return false;

        rehash(required_buckets);
        return true;
    }

    /// Make room for this many elements
    void rehash(uint64_t required_buckets) {
        if (required_buckets < _num_colls)
            return;

        uint64_t buckets = _num_colls > 65536 ? (1u << 16) : 8u;
        while (buckets < required_buckets) {
            buckets *= 2;
        }
        if (buckets >= max_size() || buckets < _num_colls)
            throw std::length_error("emhash3::HashSet: too many elements");

        const auto num_buckets = static_cast<size_type>(buckets);
        auto new_pairs = alloc_bucket(static_cast<size_type>(2ull + num_buckets * 2));
        auto old_pairs = _pairs;

#if EMH_REHASH_LOG
        const auto old_num_mains = _num_mains;
#endif
#ifndef NDEBUG
        const auto old_size = size();
#endif

        const auto old_main_buckets = _mains_buckets;
        const auto old_total_buckets = _total_buckets;

        _colls_buckets = num_buckets;
        _mains_buckets = num_buckets;
        _total_buckets = _colls_buckets + _mains_buckets;

        _main_mask = _mains_buckets - 1;
        _coll_mask = _colls_buckets - 1;
        _pairs = new_pairs;
        _num_mains = 0;
        _num_colls = 0;

        start_bucket_lifetimes(_pairs, static_cast<size_type>(_total_buckets + 2));
        if (sizeof(PairT) <= EMH_CACHE_LINE_SIZE / 2)
            memset(static_cast<void*>(_pairs), static_cast<int>(static_cast<uint32_t>(-1u)),
                   _total_buckets * sizeof(_pairs[0]));
        else {
            for (size_type bucket = 0; bucket < _total_buckets; bucket++)
                EMH_BUCKET(_pairs, bucket) = INACTIVE;
        }
        EMH_BUCKET(_pairs, _total_buckets) = 1;

        // Move every live entry into the new table with the same placement rules
        // as insert(). A main bucket with an even counter holds no key of its own
        // (it only counts collision entries). The previous two-pass scheme parked
        // deferred buckets in the .second field of old main buckets, which could
        // overwrite the counters of buckets that had not been visited yet and
        // silently drop entries with non-trivial keys.
        for (size_type src_bucket = 0; src_bucket < old_total_buckets; src_bucket++) {
            const auto bucket_size = EMH_BUCKET(old_pairs, src_bucket);
            if (bucket_size == INACTIVE || (src_bucket < old_main_buckets && bucket_size % 2 == 0))
                continue;

            auto& key = EMH_KEY(old_pairs, src_bucket);
            const auto new_main_bucket = hash_main_bucket(key);
            const auto bucket = find_unique_bucket(key);
            new_key(std::move(key), bucket, new_main_bucket);
            destroy_key(old_pairs, src_bucket);
        }

        dealloc_bucket(old_pairs, old_total_buckets > 0 ? 2 + old_total_buckets : 0);

        assert(size() == old_size);

#if EMH_REHASH_LOG
        if (_num_colls > 100000) {
            char buff[255] = {0};
            snprintf(buff, sizeof(buff), "    _num_colls/main_factor/coll_factor/K/pack = %u/%.2lf%%/%.2lf%%/%s/%zd",
                     _num_colls, old_num_mains * 100.0 / old_main_buckets, 100.0 * _num_colls / _colls_buckets,
                     typeid(KeyT).name(), sizeof(_pairs[0]));
#ifdef EMH_LOG
            static size_type ihashs = 0;
            EMH_LOG() << "|rhash_nums = " << ihashs++ << "|" << __FUNCTION__ << "|" << buff << std::endl;
#else
            puts(buff);
#endif
        }
#endif
    }

private:
    // Can we fit another element?
    inline bool check_expand_need() { return reserve(_num_colls); }

    size_type erase_key(const KeyT& key) {
        const auto bucket = hash_coll_bucket(key);
        auto next_bucket = EMH_BUCKET(_pairs, bucket);
        if (next_bucket == INACTIVE)
            return INACTIVE;

        const auto eqkey = _eq(key, EMH_KEY(_pairs, bucket));
        if (next_bucket == bucket)
            return eqkey ? static_cast<size_type>(bucket) : INACTIVE;
        else if (eqkey) {
            const auto nbucket = EMH_BUCKET(_pairs, next_bucket);
            if (is_trivial_key<KeyT>::value)
                std::swap(EMH_KEY(_pairs, bucket), EMH_KEY(_pairs, next_bucket));
            else
                EMH_KEY(_pairs, bucket) = EMH_KEY(_pairs, next_bucket);
            EMH_BUCKET(_pairs, bucket) = static_cast<size_type>((nbucket == next_bucket) ? bucket : nbucket);
            return next_bucket;
        } else if (EMH_UNLIKELY(bucket != hash_coll_bucket(EMH_KEY(_pairs, bucket))))
            return INACTIVE;

        auto prev_bucket = bucket;
        while (true) {
            const auto nbucket = EMH_BUCKET(_pairs, next_bucket);
            if (_eq(key, EMH_KEY(_pairs, next_bucket))) {
                EMH_BUCKET(_pairs, prev_bucket) =
                    static_cast<size_type>((nbucket == next_bucket) ? prev_bucket : nbucket);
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
        const auto next_bucket = EMH_BUCKET(_pairs, bucket);
        const auto main_bucket = hash_coll_bucket(EMH_KEY(_pairs, bucket));
        if (bucket == main_bucket) {
            if (bucket != next_bucket) {
                const auto nbucket = EMH_BUCKET(_pairs, next_bucket);
                if (is_trivial_key<KeyT>::value)
                    std::swap(EMH_KEY(_pairs, bucket), EMH_KEY(_pairs, next_bucket));
                else
                    EMH_KEY(_pairs, bucket) = EMH_KEY(_pairs, next_bucket);
                EMH_BUCKET(_pairs, bucket) = (nbucket == next_bucket) ? bucket : nbucket;
            }
            return next_bucket;
        }

        const auto prev_bucket = find_prev_bucket(static_cast<size_type>(main_bucket), static_cast<size_type>(bucket));
        EMH_BUCKET(_pairs, prev_bucket) = static_cast<size_type>((bucket == next_bucket) ? prev_bucket : next_bucket);
        return static_cast<size_type>(bucket);
    }

    // Find the bucket with this key, or return bucket size
    size_type find_colls_bucket(const KeyT& key) const {
        if (_mains_buckets == 0)
            return _total_buckets;
        const auto main_bucket = hash_main_bucket(key);
        const auto bucket_size = EMH_BUCKET(_pairs, main_bucket);

        {
            if (bucket_size == INACTIVE)
                return _total_buckets;
            else if (_eq(key, EMH_KEY(_pairs, main_bucket)) && bucket_size % 2 > 0)
                return main_bucket;
            else if (bucket_size == 1)
                return _total_buckets;
        }

        const auto bucket = hash_coll_bucket(key);
        auto next_bucket = EMH_BUCKET(_pairs, bucket);
        if (next_bucket == INACTIVE)
            return _total_buckets;
        else if (_eq(key, EMH_KEY(_pairs, bucket)))
            return static_cast<size_type>(bucket);
        else if (next_bucket == bucket)
            return _total_buckets;

        // find next linked bucket
        while (true) {
            if (_eq(key, EMH_KEY(_pairs, next_bucket)))
                return next_bucket;

            const auto nbucket = EMH_BUCKET(_pairs, next_bucket);
            if (nbucket == next_bucket)
                break;
            next_bucket = nbucket;
        }

        return _total_buckets;
    }

    size_type reset_coll_bucket(const size_type main_bucket, const size_type bucket) {
        const auto next_bucket = EMH_BUCKET(_pairs, bucket);
        const auto new_bucket = find_empty_bucket(next_bucket);
        const auto prev_bucket = find_prev_bucket(main_bucket, bucket);
        EMH_BUCKET(_pairs, prev_bucket) = new_bucket;
        EMH_BUCKET(_pairs, new_bucket) = (next_bucket == bucket) ? new_bucket : next_bucket;
        construct_key(_pairs, new_bucket, std::move(EMH_KEY(_pairs, bucket)));
        destroy_key(_pairs, bucket);
        EMH_BUCKET(_pairs, bucket) = INACTIVE;
        return static_cast<size_type>(bucket);
    }

    /*
    ** inserts a new key into a hash table; first check whether key's main
    ** bucket/position is free. If not, check whether colliding node/bucket is in its main
    ** position or not: if it is not, move colliding bucket to an empty place and
    ** put new key in its main position; otherwise (colliding bucket is in its main
    ** position), new key goes to an empty position.
    */
    size_type find_or_allocate(const KeyT& key) {
        const auto bucket = hash_coll_bucket(key);
        const auto& bucket_key = EMH_KEY(_pairs, bucket);
        auto next_bucket = EMH_BUCKET(_pairs, bucket);
        if (next_bucket == INACTIVE || _eq(key, bucket_key))
            return static_cast<size_type>(bucket);

        // check current bucket_key is in main bucket or not
        const auto main_bucket = hash_coll_bucket(bucket_key);
        if (main_bucket != bucket)
            return reset_coll_bucket(static_cast<size_type>(main_bucket), static_cast<size_type>(bucket));
        else if (next_bucket == bucket)
            return EMH_BUCKET(_pairs, next_bucket) = find_empty_bucket(next_bucket);

        // find next linked bucket and check key
        while (true) {
            if (_eq(key, EMH_KEY(_pairs, next_bucket))) {
#if EMH_LRU_SET
                std::swap(EMH_KEY(_pairs, bucket), EMH_KEY(_pairs, next_bucket));
                return static_cast<size_type>(bucket);
#else
                return next_bucket;
#endif
            }

            const auto nbucket = EMH_BUCKET(_pairs, next_bucket);
            if (nbucket == next_bucket)
                break;
            next_bucket = nbucket;
        }

        // find a new empty and link it to tail
        const auto new_bucket = find_empty_bucket(next_bucket);
        return EMH_BUCKET(_pairs, next_bucket) = new_bucket;
    }

    // key is not in this map. Find a place to put it.
    size_type find_empty_bucket(size_type bucket_from) const {
        const auto bucket = ++bucket_from;
        if (EMH_BUCKET(_pairs, bucket) == INACTIVE)
            return static_cast<size_type>(bucket);

        bucket_from = next_coll_bucket(bucket_from + 1);
        if (EMH_BUCKET(_pairs, bucket_from) == INACTIVE)
            return bucket_from;

        constexpr auto max_probe_length =
            2 + EMH_CACHE_LINE_SIZE / sizeof(PairT); // cpu cache line 64 byte,2-3 cache line miss

        for (size_type slot = 1, step = 2;; slot += ++step) {
            auto probe_bucket = next_coll_bucket(bucket_from + slot);
            if (EMH_BUCKET(_pairs, probe_bucket) == INACTIVE || EMH_BUCKET(_pairs, ++probe_bucket) == INACTIVE)
                return probe_bucket;

            if (step >= max_probe_length) {
                auto bucket3 = next_coll_bucket(_num_mains + step);
                if (EMH_BUCKET(_pairs, bucket3) == INACTIVE || EMH_BUCKET(_pairs, ++bucket3) == INACTIVE)
                    return bucket3;

                auto bucket2 = next_coll_bucket(bucket + slot * slot); // switch to square search
                if (EMH_BUCKET(_pairs, bucket2) == INACTIVE || EMH_BUCKET(_pairs, ++bucket2) == INACTIVE)
                    return bucket2;
            }
        }
    }

    size_type find_last_bucket(size_type main_bucket) const {
        auto next_bucket = EMH_BUCKET(_pairs, main_bucket);
        if (next_bucket == main_bucket)
            return main_bucket;

        while (true) {
            const auto nbucket = EMH_BUCKET(_pairs, next_bucket);
            if (nbucket == next_bucket)
                return next_bucket;
            next_bucket = nbucket;
        }
    }

    size_type find_prev_bucket(size_type main_bucket, const size_type bucket) const {
        auto next_bucket = EMH_BUCKET(_pairs, main_bucket);
        if (next_bucket == bucket)
            return main_bucket;

        while (true) {
            const auto nbucket = EMH_BUCKET(_pairs, next_bucket);
            if (nbucket == bucket)
                return next_bucket;
            next_bucket = nbucket;
        }
    }

    size_type find_unique_bucket(const KeyT& key) {
        const auto main_bucket = hash_main_bucket(key);
        const auto main_size = EMH_BUCKET(_pairs, main_bucket);
        // An even counter means the main slot holds no key (INACTIVE or erased).
        if (main_size == INACTIVE || main_size % 2 == 0)
            return main_bucket;

        const auto bucket = hash_coll_bucket(key);
        auto next_bucket = EMH_BUCKET(_pairs, bucket);
        if (next_bucket == INACTIVE)
            return static_cast<size_type>(bucket);

        // check current bucket_key is in the collision area's home bucket or not
        const auto coll_main_bucket = hash_coll_bucket(EMH_KEY(_pairs, bucket));
        if (coll_main_bucket != bucket)
            return reset_coll_bucket(static_cast<size_type>(coll_main_bucket), static_cast<size_type>(bucket));
        else if (next_bucket != bucket)
            next_bucket = find_last_bucket(next_bucket);

        // find a new empty and link it to tail
        return EMH_BUCKET(_pairs, next_bucket) = find_empty_bucket(next_bucket);
    }

    static inline uint64_t hash64(uint64_t key) {
#if __SIZEOF_INT128__
        constexpr uint64_t k = UINT64_C(11400714819323198485);
        __uint128_t r = key;
        r *= k;
        return static_cast<uint32_t>(r >> 64) + static_cast<uint32_t>(r);
#elif _WIN64
        uint64_t high;
        constexpr uint64_t k = UINT64_C(11400714819323198485);
        return _umul128(key, k, &high) + high;
#elif 1 // alternate: mul-hash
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
#else
        return n;
#endif
    }

    template <typename K> inline size_type hash_inter(const K& key) const {
        if constexpr (std::is_integral<K>::value) {
#ifndef EMH_INT_HASH
            return static_cast<size_type>(hash64(static_cast<uint64_t>(key)));
#elif EMH_IDENTITY_HASH
            return key + (key >> (sizeof(K) * 4));
#else
            return static_cast<size_type>(_hasher(key));
#endif
        } else {
#ifndef EMH_INT_HASH
            return static_cast<size_type>(_hasher(key) * 11400714819323198485ull);
#else
            return static_cast<size_type>(_hasher(key));
#endif
        }
    }

private:
    // Minimal empty state without allocating, used by the copy constructors
    // before copy_from() populates the table.
    void init_empty() noexcept {
        _pairs = nullptr;
        _main_mask = _coll_mask = 0;
        _colls_buckets = _mains_buckets = _total_buckets = 0;
        _num_colls = _num_mains = 0;
        _mlf = 0;
    }

    // Destroy keys and release the buffer using the allocator that allocated it.
    void release_all() noexcept {
        if (!std::is_trivially_destructible<KeyT>::value)
            clearkv();
        dealloc_bucket(_pairs, _total_buckets > 0 ? 2 + _total_buckets : 0);
        _pairs = nullptr;
        _main_mask = _coll_mask = 0;
        _colls_buckets = _mains_buckets = _total_buckets = 0;
        _num_colls = _num_mains = 0;
    }

    // Adopt other's storage and leave other empty without touching allocator,
    // hasher or key_equal.
    void steal_storage_from(HashSet& other) noexcept {
        _main_mask = other._main_mask;
        _coll_mask = other._coll_mask;
        _colls_buckets = other._colls_buckets;
        _mains_buckets = other._mains_buckets;
        _total_buckets = other._total_buckets;
        _num_colls = other._num_colls;
        _num_mains = other._num_mains;
        _pairs = other._pairs;
        other._pairs = nullptr;
        other._main_mask = other._coll_mask = 0;
        other._colls_buckets = other._mains_buckets = other._total_buckets = 0;
        other._num_colls = other._num_mains = 0;
    }

    // Move other's keys into storage allocated with this set's allocator.
    // Requires *this to be empty with no storage; on success other is released,
    // on failure *this is left empty and the exception is rethrown.
    void move_elements_from(HashSet& other) {
        try {
            const auto count = static_cast<size_type>(other._num_colls + other._num_mains);
            if (count != 0) {
                reserve(count);
                for (auto it = other.begin(); it != other.end(); ++it)
                    (void)insert_unique(std::move(*it));
            }
        } catch (...) {
            if (!std::is_trivially_destructible<KeyT>::value)
                clearkv();
            dealloc_bucket(_pairs, _total_buckets > 0 ? 2 + _total_buckets : 0);
            _pairs = nullptr;
            _main_mask = _coll_mask = 0;
            _colls_buckets = _mains_buckets = _total_buckets = 0;
            _num_colls = _num_mains = 0;
            throw;
        }
        other.release_all();
    }

    // Copy other into *this, which must be in the init_empty() state.
    // If a key copy throws, destroy only the keys actually constructed and
    // release the buffer before rethrowing.
    void copy_from(const HashSet& other) {
        try {
            _pairs = alloc_bucket(2 + other._total_buckets);
            _total_buckets = other._total_buckets;
            clone(other);
        } catch (...) {
            if (!std::is_trivially_destructible<KeyT>::value)
                clearkv();
            _num_colls = _num_mains = 0;
            dealloc_bucket(_pairs, _total_buckets > 0 ? 2 + _total_buckets : 0);
            _pairs = nullptr;
            _total_buckets = _mains_buckets = _colls_buckets = 0;
            throw;
        }
    }

    // the first cache line packed
    EMH_NO_UNIQUE_ADDRESS HashT _hasher;
    EMH_NO_UNIQUE_ADDRESS EqT _eq;
    uint32_t _mlf;
    size_type _main_mask;
    size_type _coll_mask;

    size_type _colls_buckets;
    size_type _mains_buckets;
    size_type _total_buckets;

    size_type _num_colls;
    size_type _num_mains;
    PairT* _pairs;
    EMH_NO_UNIQUE_ADDRESS PairAlloc _alloc;
};
} // namespace emhash3
#if __cplusplus > 199711
// template <class Key> using emihash = emhash1::HashSet<Key, std::hash<Key>>;
#endif
