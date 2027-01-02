// File revision: 0.1.0 (not the emhash library release version; see VERSION)
// https://github.com/ktprime/emhash/blob/master/hash_table9.hpp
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

/// @file hash_table9.hpp
/// @brief Group index + dense pairs hash map (emhash9)
///
/// The index is a flat array of 88-byte blocks, each covering one group of 16
/// slots:
///
///     struct block {
///         uint8_t  fingerprints[16]; // low hash byte, 0 means empty
///         uint8_t  overflows[8];     // live count of class-c keys that probed past
///         uint32_t index[16];        // into the dense value vector
///     };
///
/// A lookup compares all sixteen fingerprints with one SIMD instruction.  The
/// overflow array holds one byte per hash class (the low three bits of the
/// hash): how many keys of that class probed past this group.  A miss stops as
/// soon as the walk reaches a group whose count for its class is zero.  An
/// insert increments the count of every group it passes, an erase decrements
/// them again (and a lazy move-home turns one into zero), so the counts stay
/// exact and never need a repair rehash.  Both the fingerprints and the counts
/// live in the first cache line, so a miss reads its bound without touching the
/// line that holds the value indices.
///
/// The blocks and the dense values share one allocation while their combined
/// size stays below EMH9_SPLIT_THRESHOLD (1 MiB).  A larger table allocates the
/// index and the values separately, so the (small) index does not share pages
/// with the (large) value buffer; every growth then costs one allocation each.
///
/// This is the "group index" described by ankerl::unordered_dense 5.0
/// (https://github.com/martinus/unordered_dense/blob/main/doc/design.md),
/// reimplemented on top of emhash's allocator and API conventions. Design and
/// implementation are adapted from unordered_dense (MIT License).
///
/// @note Header-only: just `#include "emhash/hash_table9.hpp"` and use `emhash9::HashMap`.
/// @note Not thread-safe. Concurrent read-only access is safe.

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

#include <algorithm>
#include <array>
#include <cstddef>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <new>

// SIMD group scan: SSE2 on x86, a native NEON path on aarch64 (Apple Silicon /
// Linux arm64), and a portable byte loop everywhere else.  Without the NEON
// branch every probe would compare the 16 fingerprints one byte at a time.
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define EMH9_HAVE_SSE2 1
#elif defined(__aarch64__) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
#include <arm_neon.h>
#define EMH9_HAVE_NEON 1
#endif

#if defined(_MSC_VER)
#include <intrin.h>
#endif

// Defined when this header provides hash()-precomputed lookup overloads
// (find/contains/count/erase taking a key hash from map.hash(key)).
#define EMH_HASH_LOOKUP 1

#ifndef EMH9_GROUP_SIZE
#define EMH9_GROUP_SIZE 16
#endif

// Fetch the second cache line of a group before its fingerprints are compared.
// The value index of a matching lane usually lives in that line, and issuing
// the load early hides its latency behind the SIMD compare.
#ifndef EMH9_PREFETCH_GROUP
#define EMH9_PREFETCH_GROUP 1
#endif

#ifndef EMH9_MAX_LOAD_FACTOR
#define EMH9_MAX_LOAD_FACTOR 0.80f
#endif

// Move an element back into its home group when a write-path lookup finds it
// in a later group and home has room.  Recovers most of the probe-length drift
// a churned table accumulates, at the cost of one load and two stores.
#ifndef EMH9_HOME_RELOCATE
#define EMH9_HOME_RELOCATE 1
#endif

// When there are fewer than one live value per this many groups, clear() can
// walk each value's probe path and clear only occupied slots instead of
// writing the whole index.  A failed walk falls back to a full memset.
#ifndef EMH9_CLEAR_GROUPS_PER_ENTRY
#define EMH9_CLEAR_GROUPS_PER_ENTRY 8
#endif

// The probe loop must be inlined into find()/insert(): at -O2 a large TU
// otherwise emits an out-of-line call, which keeps the group index in memory
// and lengthens the dependent load chain measured by the lookup.
#if defined(_MSC_VER)
#define EMH9_FORCEINLINE __forceinline
#define EMH9_NOINLINE __declspec(noinline)
#elif defined(__GNUC__)
#define EMH9_FORCEINLINE __attribute__((always_inline)) inline
#define EMH9_NOINLINE __attribute__((noinline))
#else
#define EMH9_FORCEINLINE inline
#define EMH9_NOINLINE
#endif

namespace emhash9 {

/// One group of sixteen slots: the fingerprints, one overflow counter per hash
/// class, and the value indices.  All sixteen slots hold entries.
struct group_block {
    uint8_t fingerprints[EMH9_GROUP_SIZE]; // 0 = empty, otherwise low hash byte (0 mapped to 8)
    uint8_t overflows[8];                  // live count of class-c keys that probed past this group
    uint32_t index[EMH9_GROUP_SIZE];       // position in the dense value vector
};

static_assert(sizeof(group_block) == 88, "group_block must stay a single 88-byte unit");

/// A counter saturated at 255 is never decremented again: it keeps the miss
/// bound conservative instead of under-counting under a degenerate hash.
constexpr uint8_t OVERFLOW_SATURATED = 255;

namespace detail {

/// Index of the lowest set bit. The argument must be non-zero.
inline uint32_t ctz32(uint32_t x) noexcept {
#if defined(_MSC_VER)
    unsigned long i;
    _BitScanForward(&i, x);
    return static_cast<uint32_t>(i);
#else
    return static_cast<uint32_t>(__builtin_ctz(x));
#endif
}

#if defined(EMH9_HAVE_NEON)
/// 16-bit mask of the lanes of `bytes` that equal `value`.
inline uint32_t neon_match_mask(const uint8_t* bytes, uint8_t value) noexcept {
    const uint8x16_t eq = vceqq_u8(vld1q_u8(bytes), vdupq_n_u8(value));
    // Each 16-bit pair of match bytes narrows to one byte holding the match
    // nibble of the even lane in 0x0F and of the odd lane in 0xF0.
    const uint8x8_t pairs = vshrn_n_u16(vreinterpretq_u16_u8(eq), 4);
    const uint8x8_t even_bits = vand_u8(pairs, vdup_n_u8(0x01));
    const uint8x8_t odd_bits = vshr_n_u8(vand_u8(pairs, vdup_n_u8(0xF0)), 7);
    // Interleave back into lane order: bytes 0..7 and 8..15, then fold each
    // eight 0/1 lanes into eight bits with a variable shift and a horizontal add.
    const uint8x8_t lo_lanes = vzip1_u8(even_bits, odd_bits);
    const uint8x8_t hi_lanes = vzip2_u8(even_bits, odd_bits);
    static constexpr int8_t shift_lanes[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    const int8x8_t shifts = vld1_s8(shift_lanes);
    const uint32_t lo = vaddv_u8(vshl_u8(lo_lanes, shifts));
    const uint32_t hi = vaddv_u8(vshl_u8(hi_lanes, shifts));
    return lo | (hi << 8);
}
#endif

/// Bit i set when byte i of `bytes` equals `value`.
inline uint32_t match_byte(const uint8_t* bytes, uint8_t value) noexcept {
#if defined(EMH9_HAVE_SSE2)
    const __m128i haystack = _mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes));
    const __m128i needle = _mm_set1_epi8(static_cast<char>(value));
    return static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(haystack, needle)));
#elif defined(EMH9_HAVE_NEON)
    return neon_match_mask(bytes, value);
#else
    uint32_t mask = 0;
    for (uint32_t i = 0; i < EMH9_GROUP_SIZE; ++i)
        mask |= static_cast<uint32_t>(bytes[i] == value) << i;
    return mask;
#endif
}

/// Stored fingerprint: the low hash byte, with 0 remapped to 8 so that 0 can
/// mean "empty" while the low three bits (the hash class) stay unchanged.
inline uint8_t fingerprint(uint64_t hash) noexcept {
    const uint8_t fp = static_cast<uint8_t>(hash);
    return fp ? fp : 8;
}

/// The fingerprint of every hash byte replicated into all four bytes of a
/// 32-bit word.  Broadcasting that word costs one `movd` + `pshufd`, where
/// building it arithmetically costs a select plus three unpack/shuffle steps on
/// the critical path of every probe.
inline constexpr std::array<uint32_t, 256> make_fingerprint_words() noexcept {
    std::array<uint32_t, 256> words{};
    for (uint32_t i = 0; i < 256; ++i)
        words[i] = (i == 0 ? 8u : i) * 0x01010101u;
    return words;
}

inline constexpr std::array<uint32_t, 256> fingerprint_words = make_fingerprint_words();

/// Bit i set when byte i of `bytes` equals the repeated byte of `word`.
inline uint32_t match_fingerprint(const uint8_t* bytes, uint32_t word) noexcept {
#if defined(EMH9_HAVE_SSE2)
    const __m128i haystack = _mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes));
    return static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(haystack, _mm_set1_epi32(static_cast<int>(word)))));
#elif defined(EMH9_HAVE_NEON)
    return neon_match_mask(bytes, static_cast<uint8_t>(word));
#else
    return match_byte(bytes, static_cast<uint8_t>(word));
#endif
}

/// Pull the second half of a group (from byte 64, i.e. index[10..15]) into L1
/// while the fingerprints are being compared.
/// EMH9_PREFETCH_GROUP == 1 (default): single prefetch at +64.
/// EMH9_PREFETCH_GROUP == 2: second prefetch at +87 (udm 风格，覆盖 group_block 最后一个缓存行).
inline void prefetch_group(const void* block) noexcept {
#if EMH9_PREFETCH_GROUP
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(static_cast<const char*>(block) + 64);
#if EMH9_PREFETCH_GROUP >= 2
    __builtin_prefetch(static_cast<const char*>(block) + 87);
#endif
#elif defined(_MSC_VER) && (defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
    _mm_prefetch(reinterpret_cast<const char*>(block) + 64, _MM_HINT_T0);
#if EMH9_PREFETCH_GROUP >= 2
    _mm_prefetch(reinterpret_cast<const char*>(block) + 87, _MM_HINT_T0);
#endif
#else
    (void)block;
#endif
#else
    (void)block;
#endif
}

/// True when HashT declares `is_avalanching`, the marker absl, folly and
/// ankerl::unordered_dense use for "every input bit already reaches every
/// output bit".  Those hashes are used as-is.
template <typename H, typename = void> struct is_avalanching : std::false_type {};

template <typename H> struct is_avalanching<H, std::void_t<typename H::is_avalanching>> : std::true_type {};

template <typename H> inline constexpr bool is_avalanching_v = is_avalanching<H>::value;

/// MurmurHash3's 64-bit finalizer.  Two multiplies and three shifts turn a
/// structured hash into one whose every bit depends on every input bit, which
/// is what the fingerprint byte and the group index need.
inline uint64_t mix64(uint64_t x) noexcept {
    x ^= x >> 33;
    x *= UINT64_C(0xff51afd7ed558ccd);
    x ^= x >> 33;
    x *= UINT64_C(0xc4ceb9fe1a85ec53);
    x ^= x >> 33;
    return x;
}

#if defined(EMH9_ERASE_STATS)
/// Filled by erase() when the header is built with -DEMH9_ERASE_STATS: how
/// often the iterator's coordinates were still valid, and how many slot
/// probes the whole run needed.  Declared only under that macro.
struct erase_stats {
    static inline uint64_t erases = 0;
    static inline uint64_t hint_hits = 0;
    static inline uint64_t hint_misses = 0;
    static inline uint64_t slot_probes = 0;
};
#endif

// Integer finalizer compatible with ankerl::unordered_dense::detail::hash_int
// (mix(x, 0x9E3779B97F4A7C15), one MUL + XOR).  Paired with `is_avalanching`,
// h9's hash_key2 uses its output directly without the two-stage mix64 chain,
// matching udm's 4-cycle finalizer instead of paying ~12 cycles on every find.
inline uint64_t hash_int(uint64_t x) noexcept {
#if defined(__SIZEOF_INT128__)
    __uint128_t r = x;
    r *= 0x9E3779B97F4A7C15ULL;
    auto lo = static_cast<uint64_t>(r);
    auto hi = static_cast<uint64_t>(r >> 64U);
    return lo ^ hi;
#elif defined(_MSC_VER) && defined(_M_X64)
    unsigned __int64 hi;
    const unsigned __int64 lo = _umul128(x, 0x9E3779B97F4A7C15ULL, &hi);
    return static_cast<uint64_t>(lo ^ hi);
#else
    // Portable 64x64 -> 128 multiply using 32-bit limbs.
    const uint64_t k = 0x9E3779B97F4A7C15ULL;
    const uint64_t lo = x & 0xFFFFFFFFULL;
    const uint64_t hi = x >> 32U;
    const uint64_t klo = k & 0xFFFFFFFFULL;
    const uint64_t khi = k >> 32U;
    const uint64_t p0 = lo * klo;
    const uint64_t p1 = lo * khi;
    const uint64_t p2 = hi * klo;
    const uint64_t p3 = hi * khi;
    const uint64_t mid = (p0 >> 32U) + (p1 & 0xFFFFFFFFULL) + (p2 & 0xFFFFFFFFULL);
    const uint64_t low = (p0 & 0xFFFFFFFFULL) | (mid << 32U);
    const uint64_t high = p3 + (p1 >> 32U) + (p2 >> 32U) + (mid >> 32U);
    return low ^ high;
#endif
}

// Detail-level default hasher specialization for machine integers / pointers:
// use hash_int above and declare is_avalanching so hash_key2 skips mix64.
template <typename T, typename Enable = void> struct hash {
    auto operator()(T const& x) const noexcept -> std::size_t { return static_cast<std::size_t>(::std::hash<T>{}(x)); }
};
// All integral keys (bool, char, short, int, long, long long and unsigned
// variants) go through hash_int: identity std::hash would otherwise force
// mix64 on every lookup and insert.
template <typename T> struct hash<T, std::enable_if_t<std::is_integral<T>::value>> {
    using is_avalanching = void;
    auto operator()(T x) const noexcept -> std::size_t {
        return static_cast<std::size_t>(hash_int(static_cast<std::uint64_t>(x)));
    }
};
// Default string hashers use emh_wyhash and declare is_avalanching, so the
// default HashMap<std::string, V> avoids std::hash<string> (byte-at-a-time FNV
// on MSVC) and the mix64 step on every lookup.
template <typename CharT, typename Traits, typename Alloc> struct hash<std::basic_string<CharT, Traits, Alloc>, void> {
    using is_avalanching = void;
    auto operator()(const std::basic_string<CharT, Traits, Alloc>& s) const noexcept -> std::size_t {
        return static_cast<std::size_t>(emh_wyhash(s.data(), s.size() * sizeof(CharT), 0));
    }
};
template <typename CharT, typename Traits> struct hash<std::basic_string_view<CharT, Traits>, void> {
    using is_avalanching = void;
    auto operator()(std::basic_string_view<CharT, Traits> s) const noexcept -> std::size_t {
        return static_cast<std::size_t>(emh_wyhash(s.data(), s.size() * sizeof(CharT), 0));
    }
};

/// True when comparing two keys of this type is a function call (e.g. a
/// std::string memcmp) rather than a register compare.  A lookup whose key
/// compare is a call keeps the rare overflow walk out of line so the home
/// path's live values are not spilled across the first compare.
template <typename Key>
struct key_compare_is_call : std::bool_constant<!std::is_trivially_copy_constructible<Key>::value> {};
template <typename CharT, typename Traits, typename Alloc>
struct key_compare_is_call<std::basic_string<CharT, Traits, Alloc>> : std::true_type {};
template <typename CharT, typename Traits>
struct key_compare_is_call<std::basic_string_view<CharT, Traits>> : std::true_type {};
template <typename Key> inline constexpr bool key_compare_is_call_v = key_compare_is_call<Key>::value;

} // namespace detail

/// A transparent, avalanching hasher for string-family keys, mirroring
/// emhash8::string_hash. Pair it with std::equal_to<> for heterogeneous lookup:
///
///   emhash9::HashMap<std::string, int, emhash9::string_hash, std::equal_to<>>
///
/// The functor declares `is_avalanching`, so hash_key() uses its output as-is
/// instead of adding mix64 on top. On MSVC, where std::hash<std::string> is
/// byte-at-a-time FNV, this is the difference between a 64-byte key costing
/// ~75 ns and ~4 ns on the lookup's dependency chain; the whole-table A/B in
/// bench/framework measured +56~259% on find and +38~43% on insert.
struct string_hash {
    using is_transparent = void;
    using is_avalanching = void;

    std::size_t operator()(const char* s) const noexcept { return emh_wyhash(s, std::strlen(s), 0); }
    std::size_t operator()(std::string_view s) const noexcept { return emh_wyhash(s.data(), s.size(), 0); }
    std::size_t operator()(const std::string& s) const noexcept { return emh_wyhash(s.data(), s.size(), 0); }
};

template <typename KeyT, typename ValueT, typename HashT = detail::hash<KeyT>, typename EqT = std::equal_to<KeyT>,
          typename AllocT = std::allocator<std::pair<KeyT, ValueT>>>
class HashMap {
    static_assert(std::is_copy_constructible<KeyT>::value || std::is_move_constructible<KeyT>::value,
                  "KeyT must be copy-constructible or move-constructible");
    static_assert(std::is_copy_constructible<ValueT>::value || std::is_move_constructible<ValueT>::value,
                  "ValueT must be copy-constructible or move-constructible");
    static_assert(std::is_invocable_v<HashT, const KeyT&>, "HashT must be callable with const KeyT&");
    static_assert(std::is_invocable_v<EqT, const KeyT&, const KeyT&>,
                  "HashT must be callable with (const KeyT&, const KeyT&)");

public:
    using key_type = KeyT;
    using mapped_type = ValueT;
    using value_type = std::pair<KeyT, ValueT>;
    using size_type = uint32_t;
    using difference_type = std::ptrdiff_t;
    using hasher = HashT;
    using key_equal = EqT;
    using allocator_type = AllocT;
    using reference = value_type&;
    using const_reference = const value_type&;
    using pointer = value_type*;
    using const_pointer = const value_type*;
    static constexpr size_type INVALID = size_type(-1);
    static constexpr size_type GROUP_SIZE = EMH9_GROUP_SIZE;
    static constexpr uint64_t HASH_SEED = UINT64_C(0x9E3779B97F4A7C15);

    /// Iterator over the dense value array.
    ///
    /// A dense map cannot derive an element's index slot from its position, so
    /// an erase that only receives a pointer has to hash the key and probe for
    /// the slot it already found once.  The iterator therefore carries the
    /// coordinates of the slot when the operation that produced it knew them
    /// (find, insert, erase's return value), and `invalidate`s them as soon as
    /// the iterator is stepped, since neighbours live in unrelated slots.
    /// Erase uses them only after checking that the slot still holds this
    /// value index, so a stale hint costs one cached load, never correctness.
    template <bool Const> class iter {
        using elem_type = std::conditional_t<Const, const typename HashMap::value_type, typename HashMap::value_type>;

        elem_type* _ptr = nullptr;
        uint32_t _group = INVALID;
        uint32_t _slot = INVALID;

        friend class HashMap;

        constexpr iter(elem_type* ptr, uint32_t group, uint32_t slot) noexcept
            : _ptr(ptr), _group(group), _slot(slot) {}

    public:
        using iterator_category = std::random_access_iterator_tag;
        using value_type = typename HashMap::value_type;
        using difference_type = std::ptrdiff_t;
        using pointer = elem_type*;
        using reference = elem_type&;

        constexpr iter() noexcept = default;

        /// iterator -> const_iterator
        template <bool C = Const, typename = std::enable_if_t<C>>
        constexpr iter(const iter<false>& other) noexcept
            : _ptr(other._ptr), _group(other._group), _slot(other._slot) {}

        constexpr reference operator*() const noexcept { return *_ptr; }
        constexpr pointer operator->() const noexcept { return _ptr; }
        constexpr reference operator[](difference_type n) const noexcept { return _ptr[n]; }

        iter& operator++() noexcept {
            ++_ptr;
            _group = _slot = INVALID;
            return *this;
        }
        iter operator++(int) noexcept {
            iter tmp = *this;
            ++*this;
            return tmp;
        }
        iter& operator--() noexcept {
            --_ptr;
            _group = _slot = INVALID;
            return *this;
        }
        iter operator--(int) noexcept {
            iter tmp = *this;
            --*this;
            return tmp;
        }
        iter& operator+=(difference_type n) noexcept {
            _ptr += n;
            _group = _slot = INVALID;
            return *this;
        }
        iter& operator-=(difference_type n) noexcept {
            _ptr -= n;
            _group = _slot = INVALID;
            return *this;
        }

        friend iter operator+(iter it, difference_type n) noexcept { return it += n; }
        friend iter operator+(difference_type n, iter it) noexcept { return it += n; }
        friend iter operator-(iter it, difference_type n) noexcept { return it -= n; }
        friend difference_type operator-(const iter& a, const iter& b) noexcept { return a._ptr - b._ptr; }

        friend bool operator==(const iter& a, const iter& b) noexcept { return a._ptr == b._ptr; }
        friend bool operator!=(const iter& a, const iter& b) noexcept { return a._ptr != b._ptr; }
        friend bool operator<(const iter& a, const iter& b) noexcept { return a._ptr < b._ptr; }
        friend bool operator>(const iter& a, const iter& b) noexcept { return a._ptr > b._ptr; }
        friend bool operator<=(const iter& a, const iter& b) noexcept { return a._ptr <= b._ptr; }
        friend bool operator>=(const iter& a, const iter& b) noexcept { return a._ptr >= b._ptr; }
    };

    using iterator = iter<false>;
    using const_iterator = iter<true>;

private:
    /// The group index and the value buffer share a single allocation while
    /// their combined byte size stays below EMH9_SPLIT_THRESHOLD: the index
    /// comes first, the values follow it.  One allocation per grow skips an
    /// allocator round trip, and both regions land on the same pages, so a
    /// probe that reads a group and then its value faults in half the pages a
    /// second allocation would have needed.  Above the threshold the two are
    /// allocated separately, which keeps the index out of the value buffer's
    /// pages and lets a large table free the two at their own sizes.
#ifndef EMH9_SPLIT_THRESHOLD
#define EMH9_SPLIT_THRESHOLD (1u << 20)
#endif

// Erase coordinates: a per-value (group, slot) record so erase() repoints the
// moved element with a read instead of a second hash + probe.  Costs 4 bytes
// per element and 3-11% on insert, and buys 24-41% on erase at 5M keys; it is
// therefore on automatically once the value is large enough for the extra
// array to be a small fraction of the table and the key is trivially copy
// constructible.  Override with -DEMH9_ERASE_COORD=0 (off) or 1 (force on).
#ifndef EMH9_ERASE_COORD
#define EMH9_ERASE_COORD -1
#endif

#define EMH9_ASSERT(x) assert(x)

    /// auto: 4 bytes per element is <= 12.5% of a 32-byte value slot, and the
    /// key must be cheap to re-hash/re-probe.  Non-trivial keys such as
    /// std::string are excluded even when the value is large (pair<string,int>
    /// is 40 bytes): for them the extra array traffic costs more than the
    /// saved probe.
    static constexpr bool kEraseCoord =
        EMH9_ERASE_COORD >= 0 ? (EMH9_ERASE_COORD != 0)
                              : (sizeof(value_type) >= 32 && std::is_trivially_copy_constructible_v<key_type>);

    static constexpr std::size_t kArenaAlign = alignof(value_type) > alignof(group_block) ? alignof(value_type)
                                                                                          : alignof(group_block);

    /// One unit of the single-allocation path, aligned for both the index and
    /// the values; the allocator is rebound to it so `allocate` honours that
    /// alignment.
    struct alignas(kArenaAlign) arena_unit {
        unsigned char bytes[kArenaAlign];
    };
    static_assert(sizeof(arena_unit) == kArenaAlign, "arena_unit must not carry padding");

    using PairAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<value_type>;
    using PairAllocTraits = std::allocator_traits<PairAlloc>;
    using IndexAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<group_block>;
    using IndexAllocTraits = std::allocator_traits<IndexAlloc>;
    using ArenaAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<arena_unit>;
    using ArenaAllocTraits = std::allocator_traits<ArenaAlloc>;
    using CoordAlloc = typename std::allocator_traits<AllocT>::template rebind_alloc<uint32_t>;
    using CoordAllocTraits = std::allocator_traits<CoordAlloc>;

    EMH_NO_UNIQUE_ADDRESS PairAlloc _alloc;
    value_type* _pairs = nullptr;
    group_block* _blocks = nullptr;
    uint32_t* _coords = nullptr;
    // Meta slot (group * GROUP_SIZE + slot) of the element most recently
    // inserted; INVALID when there is none or the element was erased.  A
    // following erase() of the same key validates the slot with one fingerprint
    // check and skips the probe.
    uint32_t _last_meta = INVALID;
    size_type _num_filled = 0;
    size_type _capacity = 0;   // value slots allocated in _pairs
    size_type _num_groups = 0; // power of two
    size_type _mask = 0;
    size_type _max_filled = 0; // groups * GROUP_SIZE * max_load_factor
    float _max_load_factor = EMH9_MAX_LOAD_FACTOR;
    EMH_NO_UNIQUE_ADDRESS mutable hasher _hasher;
    EMH_NO_UNIQUE_ADDRESS mutable key_equal _key_equal;

public:
    // ------------------------------------------------------------------
    // construction / destruction
    // ------------------------------------------------------------------
    HashMap() = default;

    explicit HashMap(const AllocT& alloc) : _alloc(alloc) {}

    /// Pre-allocate room for about `bucket_count` elements.
    explicit HashMap(size_type bucket_count) { reserve(bucket_count); }

    HashMap(const HashMap& other)
        : _alloc(PairAllocTraits::select_on_container_copy_construction(other._alloc)),
          _max_load_factor(other._max_load_factor), _hasher(other._hasher), _key_equal(other._key_equal) {
        clone_from(other);
    }

    HashMap(HashMap&& other) noexcept(std::is_nothrow_move_constructible<PairAlloc>::value)
        : _alloc(std::move(other._alloc)), _pairs(other._pairs), _blocks(other._blocks), _coords(other._coords),
          _last_meta(other._last_meta), _num_filled(other._num_filled), _capacity(other._capacity),
          _num_groups(other._num_groups), _mask(other._mask), _max_filled(other._max_filled),
          _max_load_factor(other._max_load_factor), _hasher(std::move(other._hasher)),
          _key_equal(std::move(other._key_equal)) {
        other._pairs = nullptr;
        other._blocks = nullptr;
        other._coords = nullptr;
        other._last_meta = INVALID;
        other._num_filled = other._capacity = other._num_groups = other._mask = other._max_filled = 0;
    }

    template <typename It, typename = std::enable_if_t<!std::is_integral_v<It>>> HashMap(It first, It last) {
        reserve(static_cast<size_type>(std::distance(first, last)));
        for (; first != last; ++first)
            insert(*first);
    }

    HashMap(std::initializer_list<value_type> list) {
        reserve(static_cast<size_type>(list.size()));
        for (const auto& v : list)
            insert(v);
    }

    ~HashMap() { destroy_all(); }

    HashMap& operator=(const HashMap& other) {
        if (this == &other)
            return *this;
        if constexpr (PairAllocTraits::propagate_on_container_copy_assignment::value) {
            if (_alloc != other._alloc) {
                destroy_all();
                _alloc = other._alloc;
            }
        }
        clear();
        _max_load_factor = other._max_load_factor;
        _hasher = other._hasher;
        _key_equal = other._key_equal;
        clone_from(other);
        return *this;
    }

    HashMap& operator=(HashMap&& other) noexcept((PairAllocTraits::propagate_on_container_move_assignment::value ||
                                                  PairAllocTraits::is_always_equal::value) &&
                                                 std::is_nothrow_move_assignable<PairAlloc>::value) {
        if (this == &other)
            return *this;
        if constexpr (PairAllocTraits::propagate_on_container_move_assignment::value) {
            destroy_all();
            _alloc = std::move(other._alloc);
            steal_from(other);
        } else if (_alloc == other._alloc) {
            destroy_all();
            steal_from(other);
        } else {
            // Unequal non-propagating allocators: memory from `other` cannot be
            // adopted by this table, so move elements into our own storage.
            move_from(other);
        }
        return *this;
    }

    HashMap& operator=(std::initializer_list<value_type> list) {
        clear();
        reserve(static_cast<size_type>(list.size()));
        for (const auto& v : list)
            insert(v);
        return *this;
    }

    allocator_type get_allocator() const { return allocator_type(_alloc); }

    // ------------------------------------------------------------------
    // iterators
    // ------------------------------------------------------------------
    iterator begin() noexcept { return iterator(_pairs, INVALID, INVALID); }
    iterator end() noexcept { return iterator(_pairs + _num_filled, INVALID, INVALID); }
    const_iterator begin() const noexcept { return const_iterator(_pairs, INVALID, INVALID); }
    const_iterator end() const noexcept { return const_iterator(_pairs + _num_filled, INVALID, INVALID); }
    const_iterator cbegin() const noexcept { return const_iterator(_pairs, INVALID, INVALID); }
    const_iterator cend() const noexcept { return const_iterator(_pairs + _num_filled, INVALID, INVALID); }

    // ------------------------------------------------------------------
    // capacity
    // ------------------------------------------------------------------
    [[nodiscard]] bool empty() const noexcept { return _num_filled == 0; }
    [[nodiscard]] size_type size() const noexcept { return _num_filled; }
    [[nodiscard]] size_type max_size() const noexcept { return INVALID - 1; }
    [[nodiscard]] size_type bucket_count() const noexcept { return static_cast<size_type>(_num_groups) * GROUP_SIZE; }
    [[nodiscard]] size_type group_count() const noexcept { return _num_groups; }

    [[nodiscard]] float load_factor() const noexcept {
        return _num_groups ? static_cast<float>(_num_filled) / static_cast<float>(bucket_count()) : 0.0f;
    }

    [[nodiscard]] float max_load_factor() const noexcept { return _max_load_factor; }

    void max_load_factor(float mlf) {
        if (mlf <= 0.1f)
            mlf = 0.1f;
        if (mlf > 0.999f)
            mlf = 0.999f;
        _max_load_factor = mlf;
        refresh_max_filled();
        if (_num_filled > max_filled())
            grow_groups(_num_groups ? _num_groups * 2 : 1);
    }

    void reserve(size_type n) {
        if (n <= _num_filled)
            return;
        if (n > max_size())
            EMH_CRASH();
        const size_type groups = groups_for(n);
        if (groups > _num_groups)
            grow_groups(groups);
        else if (n > _capacity)
            reallocate_pairs(n);
    }

    void rehash(size_type n) {
        const size_type want = groups_for(n > _num_filled ? n : _num_filled);
        if (want == _num_groups)
            return;
        set_groups(want);
    }

    void rehash(size_type n, bool force) {
        if (force)
            set_groups(groups_for(n > _num_filled ? n : _num_filled));
        else
            rehash(n);
    }

    // ------------------------------------------------------------------
    // observers
    // ------------------------------------------------------------------
    [[nodiscard]] hasher hash_function() const { return _hasher; }
    [[nodiscard]] key_equal key_eq() const { return _key_equal; }

    /// Hash a key exactly as the map does, for use with the (hash, key) overloads.
    template <typename K> [[nodiscard]] uint64_t hash(const K& key) const { return hash_key(key); }

    // ------------------------------------------------------------------
    // lookup
    // ------------------------------------------------------------------
    [[nodiscard]] EMH9_FORCEINLINE iterator find(const key_type& key) {
        uint32_t g, i;
        const size_type idx = index_of(hash_key(key), key, g, i);
        return idx == INVALID ? end() : iterator(_pairs + idx, g, i);
    }

    [[nodiscard]] EMH9_FORCEINLINE const_iterator find(const key_type& key) const {
        uint32_t g, i;
        const size_type idx = index_of(hash_key(key), key, g, i);
        return idx == INVALID ? end() : const_iterator(_pairs + idx, g, i);
    }

    /// Heterogeneous lookup: enabled when HashT and EqT accept K.
    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    [[nodiscard]] EMH9_FORCEINLINE iterator find(const K& key) {
        uint32_t g, i;
        const size_type idx = index_of(hash_key(key), key, g, i);
        return idx == INVALID ? end() : iterator(_pairs + idx, g, i);
    }

    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    [[nodiscard]] EMH9_FORCEINLINE const_iterator find(const K& key) const {
        uint32_t g, i;
        const size_type idx = index_of(hash_key(key), key, g, i);
        return idx == INVALID ? end() : const_iterator(_pairs + idx, g, i);
    }

#ifndef EMH_NO_NONSTD_API
    /// Lookup with a hash already computed by hash(key).
    [[nodiscard]] EMH9_FORCEINLINE iterator find(uint64_t prehash, const key_type& key) {
        uint32_t g, i;
        const size_type idx = index_of(prehash, key, g, i);
        return idx == INVALID ? end() : iterator(_pairs + idx, g, i);
    }

    [[nodiscard]] EMH9_FORCEINLINE const_iterator find(uint64_t prehash, const key_type& key) const {
        uint32_t g, i;
        const size_type idx = index_of(prehash, key, g, i);
        return idx == INVALID ? end() : const_iterator(_pairs + idx, g, i);
    }
#endif

    /// Portable precomputed-hash lookup. `key_hash` must come from hash(key).
    template <typename K> [[nodiscard]] EMH9_FORCEINLINE iterator find_with_hash(const K& key, uint64_t key_hash) {
        uint32_t g, i;
        const size_type idx = index_of(key_hash, key, g, i);
        return idx == INVALID ? end() : iterator(_pairs + idx, g, i);
    }

    template <typename K>
    [[nodiscard]] EMH9_FORCEINLINE const_iterator find_with_hash(const K& key, uint64_t key_hash) const {
        uint32_t g, i;
        const size_type idx = index_of(key_hash, key, g, i);
        return idx == INVALID ? end() : const_iterator(_pairs + idx, g, i);
    }

    [[nodiscard]] EMH9_FORCEINLINE bool contains(const key_type& key) const {
        return index_of(hash_key(key), key) != INVALID;
    }

    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    [[nodiscard]] EMH9_FORCEINLINE bool contains(const K& key) const {
        return index_of(hash_key(key), key) != INVALID;
    }

    [[nodiscard]] EMH9_FORCEINLINE size_type count(const key_type& key) const {
        return index_of(hash_key(key), key) != INVALID ? 1 : 0;
    }

    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    [[nodiscard]] EMH9_FORCEINLINE size_type count(const K& key) const {
        return index_of(hash_key(key), key) != INVALID ? 1 : 0;
    }

    [[nodiscard]] std::pair<iterator, iterator> equal_range(const key_type& key) {
        auto it = find(key);
        return it == end() ? std::make_pair(it, it) : std::make_pair(it, it + 1);
    }

    [[nodiscard]] std::pair<const_iterator, const_iterator> equal_range(const key_type& key) const {
        auto it = find(key);
        return it == end() ? std::make_pair(it, it) : std::make_pair(it, it + 1);
    }

    /// Heterogeneous equal_range: emhash maps keep at most one element per key.
    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    [[nodiscard]] std::pair<iterator, iterator> equal_range(const K& key) {
        auto it = find(key);
        return it == end() ? std::make_pair(it, it) : std::make_pair(it, it + 1);
    }

    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    [[nodiscard]] std::pair<const_iterator, const_iterator> equal_range(const K& key) const {
        auto it = find(key);
        return it == end() ? std::make_pair(it, it) : std::make_pair(it, it + 1);
    }

#ifndef EMH_NO_NONSTD_API
    [[nodiscard]] mapped_type* try_get(const key_type& key) {
        auto it = find(key);
        return it == end() ? nullptr : &it->second;
    }

    [[nodiscard]] const mapped_type* try_get(const key_type& key) const {
        auto it = find(key);
        return it == end() ? nullptr : &it->second;
    }

    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    [[nodiscard]] mapped_type* try_get(const K& key) {
        auto it = find(key);
        return it == end() ? nullptr : &it->second;
    }

    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    [[nodiscard]] const mapped_type* try_get(const K& key) const {
        auto it = find(key);
        return it == end() ? nullptr : &it->second;
    }
#endif

    mapped_type& at(const key_type& key) {
        auto it = find(key);
        if (it == end())
            EMH_CRASH();
        return it->second;
    }

    const mapped_type& at(const key_type& key) const {
        auto it = find(key);
        if (it == end())
            EMH_CRASH();
        return it->second;
    }

    /// Heterogeneous `at`: enabled when the hasher accepts K; equality is
    /// checked through eq_key() without materialising a KeyT when possible.
    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    mapped_type& at(const K& key) {
        auto it = find(key);
        if (it == end())
            EMH_CRASH();
        return it->second;
    }

    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    const mapped_type& at(const K& key) const {
        auto it = find(key);
        if (it == end())
            EMH_CRASH();
        return it->second;
    }

    /// The subscript goes through the insert core directly: it needs the value,
    /// not the public pair<iterator, bool>, and that pair is too large to be
    /// returned in registers.
    EMH9_FORCEINLINE mapped_type& operator[](const key_type& key) {
        return insert_core<false>(hash_key(key), key,
                                  [&](value_type* p) {
                                      emh_construct_noexcept([&] {
                                          new (static_cast<void*>(p))
                                              value_type(std::piecewise_construct, std::forward_as_tuple(key),
                                                         std::forward_as_tuple());
                                      });
                                  })
            ->second;
    }

    EMH9_FORCEINLINE mapped_type& operator[](key_type&& key) {
        return insert_core<false>(hash_key(key), key,
                                  [&](value_type* p) {
                                      emh_construct_noexcept([&] {
                                          new (static_cast<void*>(p)) value_type(std::piecewise_construct,
                                                                                 std::forward_as_tuple(std::move(key)),
                                                                                 std::forward_as_tuple());
                                      });
                                  })
            ->second;
    }

    // ------------------------------------------------------------------
    // modifiers
    // ------------------------------------------------------------------
    void clear() noexcept {
        const size_type n = _num_filled;
        bool reset_after_destroy = true;
        bool reset_before_destroy = false;

        // Sparse clear is worthwhile only when values are much rarer than
        // groups.  The walk hashes live keys, so it must finish before their
        // destructors run.  On failure the index may be partial; zero it
        // before destructing values rather than exposing that intermediate
        // state to a destructor that re-enters the map.
        if constexpr (noexcept(std::declval<const HashT&>()(std::declval<const key_type&>()))) {
            if (n != 0 && _blocks && EMH9_CLEAR_GROUPS_PER_ENTRY > 0 &&
                static_cast<uint64_t>(n) * EMH9_CLEAR_GROUPS_PER_ENTRY < _num_groups) {
                if (clear_slots_for_clear(n))
                    reset_after_destroy = false;
                else
                    reset_before_destroy = true;
            }
        }

        if (reset_before_destroy && _blocks)
            std::memset(_blocks, 0, sizeof(group_block) * _num_groups);

        value_type* const pairs = _pairs;
        for (size_type i = 0; i < n; ++i)
            pairs[i].~value_type();
        _num_filled = 0;

        // Preserve the original reset order on the ordinary path: values are
        // destroyed first, then the complete index is zeroed.
        if (reset_after_destroy && !reset_before_destroy && _blocks)
            std::memset(_blocks, 0, sizeof(group_block) * _num_groups);
        _last_meta = INVALID;
    }

    std::pair<iterator, bool> insert(const value_type& value) { return insert_value(value); }

    std::pair<iterator, bool> insert(value_type&& value) { return insert_value(std::move(value)); }

    template <typename P, typename = std::enable_if_t<std::is_constructible_v<value_type, P&&>>>
    std::pair<iterator, bool> insert(P&& value) {
        return insert_value(value_type(std::forward<P>(value)));
    }

    iterator insert(const_iterator hint, const value_type& value) {
        (void)hint;
        return insert(value).first;
    }

    iterator insert(const_iterator hint, value_type&& value) {
        (void)hint;
        return insert(std::move(value)).first;
    }

    template <typename P, typename = std::enable_if_t<std::is_constructible_v<value_type, P&&>>>
    iterator insert(const_iterator hint, P&& value) {
        (void)hint;
        return insert(std::forward<P>(value)).first;
    }

    template <typename It> void insert(It first, It last) {
        for (; first != last; ++first)
            insert(*first);
    }

    void insert(std::initializer_list<value_type> list) {
        for (const auto& v : list)
            insert(v);
    }

    template <typename... Args> EMH_INLINE std::pair<iterator, bool> emplace(Args&&... args) {
        return insert_value(value_type(std::forward<Args>(args)...));
    }

    template <typename... Args> iterator emplace_hint(const_iterator, Args&&... args) {
        return emplace(std::forward<Args>(args)...).first;
    }

    template <typename... Args>
    EMH9_FORCEINLINE std::pair<iterator, bool> try_emplace(const key_type& key, Args&&... args) {
        const uint64_t h = hash_key(key);
        return insert_impl(h, key, [&](value_type* p) {
            emh_construct_noexcept([&] {
                new (static_cast<void*>(p)) value_type(std::piecewise_construct, std::forward_as_tuple(key),
                                                       std::forward_as_tuple(std::forward<Args>(args)...));
            });
        });
    }

    template <typename... Args> EMH9_FORCEINLINE std::pair<iterator, bool> try_emplace(key_type&& key, Args&&... args) {
        const uint64_t h = hash_key(key);
        return insert_impl(h, key, [&](value_type* p) {
            emh_construct_noexcept([&] {
                new (static_cast<void*>(p)) value_type(std::piecewise_construct, std::forward_as_tuple(std::move(key)),
                                                       std::forward_as_tuple(std::forward<Args>(args)...));
            });
        });
    }

    template <typename M> std::pair<iterator, bool> insert_or_assign(const key_type& key, M&& obj) {
        auto r = try_emplace(key, std::forward<M>(obj));
        if (!r.second)
            r.first->second = std::forward<M>(obj);
        return r;
    }

    template <typename M> std::pair<iterator, bool> insert_or_assign(key_type&& key, M&& obj) {
        auto r = try_emplace(std::move(key), std::forward<M>(obj));
        if (!r.second)
            r.first->second = std::forward<M>(obj);
        return r;
    }

    iterator erase(const_iterator first, const_iterator last) {
        const auto idx_first = first - cbegin();
        const auto idx_last = last - cbegin();
        const auto count = last - first;
        const auto last_to_end = cend() - last;
        const auto mid = idx_first + (std::min)(count, last_to_end);

        auto idx = idx_first;
        while (idx != mid) {
            erase(begin() + idx);
            ++idx;
        }

        idx = idx_last;
        while (idx != mid) {
            --idx;
            erase(begin() + idx);
        }
        return begin() + idx_first;
    }

    EMH9_FORCEINLINE iterator erase(const_iterator it) {
        if (it == end())
            return end();
        const size_type idx = static_cast<size_type>(it._ptr - _pairs);
        const size_type last = _num_filled - 1;
        const uint64_t h = hash_key(_pairs[idx].first);

        // The coordinates are a hint: any mutation after this iterator was
        // produced may have swapped a different value into that slot, so they
        // are used only when the slot still holds this value index.  A dead
        // hint costs one cached load and falls back to the probe.
        uint32_t g = it._group;
        uint32_t i = it._slot;
        const bool hinted =
            g < _num_groups && i < GROUP_SIZE && _blocks[g].index[i] == idx && _blocks[g].fingerprints[i] != 0;
#if defined(EMH9_ERASE_STATS)
        ++detail::erase_stats::erases;
        if (hinted)
            ++detail::erase_stats::hint_hits;
        else
            ++detail::erase_stats::hint_misses;
#endif
        if (!hinted)
            slot_of_value(h, idx, g, i);

        uint32_t moved_g = INVALID, moved_i = INVALID;
        if (idx != last) {
            if constexpr (kEraseCoord) {
                const uint32_t c = _coords[last];
                moved_g = c / GROUP_SIZE;
                moved_i = c % GROUP_SIZE;
                EMH9_ASSERT(_blocks[moved_g].index[moved_i] == last);
            } else if (_last_meta != INVALID) {
                moved_g = _last_meta / GROUP_SIZE;
                moved_i = _last_meta % GROUP_SIZE;
                EMH9_ASSERT(_blocks[moved_g].index[moved_i] == last);
            } else {
                // The last key is hashed up front: that load is independent of
                // the probe above, so one stall pays for both.
                const uint64_t moved_hash = hash_key(_pairs[last].first);
                slot_of_value(moved_hash, last, moved_g, moved_i);
            }
        }
        // The element no longer probes past the groups it overflowed through.
        unmark_path(_blocks, _num_groups, _mask, static_cast<uint8_t>(h) & 7, static_cast<uint32_t>(home_of(h, _mask)),
                    g);
        erase_slot(g, i, moved_g, moved_i);
        // The value that was last now lives at idx, and its coordinates are
        // known, so a caller that erases in a loop skips the next probe.
        return idx < _num_filled ? iterator(_pairs + idx, moved_g, moved_i)
                                 : iterator(_pairs + _num_filled, INVALID, INVALID);
    }

    EMH_INLINE size_type erase(const key_type& key) { return erase_key(hash_key(key), key); }

    template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, key_type>>,
              typename = std::enable_if_t<std::is_invocable_v<const hasher&, const K&>>>
    size_type erase(const K& key) {
        return erase_key(hash_key(key), key);
    }

    /// Void-returning erase by iterator: same work as erase(it), without
    /// computing the follow-up iterator.
    void _erase(const_iterator it) noexcept { (void)erase(it); }

    /// Erase every element for which `pred(value_type)` holds.
    /// @return the number of erased elements.
    template <typename Pred> size_type erase_if(Pred pred) {
        const size_type old_size = _num_filled;
        for (auto it = begin(); it != end();) {
            // erase() moves the last element into `it`, so `it` already points
            // at the next element to visit (or at end()).
            if (pred(*it))
                it = erase(it);
            else
                ++it;
        }
        return old_size - _num_filled;
    }

private:
    /// Insert without checking whether the key is already present.
    /// @return the index of the new element in the value vector.
    /// @pre The key must NOT already exist; a duplicate corrupts the index.
    template <typename K, typename V> size_type insert_unique_impl(K&& key, V&& val) {
        const uint64_t h = hash_key(key);
        return insert_new(h, [&](value_type* p) {
            emh_construct_noexcept(
                [&] { new (static_cast<void*>(p)) value_type(std::forward<K>(key), std::forward<V>(val)); });
        });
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

    /// Move every element of `rhs` that has no equivalent key here, erasing the
    /// moved ones from `rhs`.  Elements with a duplicate key stay in `rhs`.
    void merge(HashMap& rhs) {
        if (rhs.empty())
            return;
        if (empty()) {
            *this = std::move(rhs);
            return;
        }
        for (auto it = rhs.begin(); it != rhs.end();) {
            // Both branches are safe for a self-merge: every key is found.
            if (find(it->first) == end()) {
                (void)insert_unique_impl(it->first, std::move(it->second));
                it = rhs.erase(it);
            } else {
                ++it;
            }
        }
    }

    /// Shrink the value buffer and the index when the table is sparsely filled.
    void shrink_to_fit(float min_factor = EMH9_MAX_LOAD_FACTOR / 4) {
        if (_num_groups <= 1 || load_factor() >= min_factor)
            return;
        const size_type groups = groups_for(_num_filled);
        const size_type cap = groups * GROUP_SIZE;
        if (groups >= _num_groups && cap >= _capacity)
            return;
        if (groups < _num_groups)
            relocate(groups, cap, false);
        else
            relocate(_num_groups, cap, true);
    }

    void swap(HashMap& other) noexcept(std::is_nothrow_swappable_v<PairAlloc>) {
        using std::swap;
        swap(_pairs, other._pairs);
        swap(_blocks, other._blocks);
        swap(_coords, other._coords);
        swap(_last_meta, other._last_meta);
        swap(_num_filled, other._num_filled);
        swap(_capacity, other._capacity);
        swap(_num_groups, other._num_groups);
        swap(_mask, other._mask);
        swap(_max_filled, other._max_filled);
        swap(_max_load_factor, other._max_load_factor);
        swap(_hasher, other._hasher);
        swap(_key_equal, other._key_equal);
        if constexpr (PairAllocTraits::propagate_on_container_swap::value)
            swap(_alloc, other._alloc);
    }

    friend void swap(HashMap& a, HashMap& b) noexcept(noexcept(a.swap(b))) { a.swap(b); }

    friend bool operator==(const HashMap& a, const HashMap& b) {
        if (a.size() != b.size())
            return false;
        for (const auto& kv : a) {
            auto it = b.find(kv.first);
            if (it == b.end() || !(it->second == kv.second))
                return false;
        }
        return true;
    }

    friend bool operator!=(const HashMap& a, const HashMap& b) { return !(a == b); }

private:
    // ------------------------------------------------------------------
    // hashing
    // ------------------------------------------------------------------
    // Homogeneous lookups (K == KeyT, i.e. the normal find/insert path) must not
    // materialise a KeyT temporary.  `static_cast<KeyT>(key)` reads like an
    // identity cast there, but it still constructs a copy: for std::string keys
    // that is a heap allocation per hash and per key comparison, which measured
    // ~3.5x slower finds than ankerl's dense map at 100k keys.  Heterogeneous
    // lookups keep the original conversion.
    template <typename K, typename H>
    [[nodiscard]] static EMH9_FORCEINLINE uint64_t hash_of(const H& hash_fn, const K& key) {
        if constexpr (std::is_same_v<std::decay_t<K>, KeyT>)
            return static_cast<uint64_t>(hash_fn(key));
        else if constexpr (std::is_invocable_v<const H&, const K&>)
            return static_cast<uint64_t>(hash_fn(key));
        else
            return static_cast<uint64_t>(hash_fn(static_cast<KeyT>(key)));
    }

    template <typename K> [[nodiscard]] EMH9_FORCEINLINE bool eq_key(const KeyT& stored, const K& key) const {
        if constexpr (std::is_same_v<std::decay_t<K>, KeyT>)
            return _key_equal(stored, key);
        else if constexpr (std::is_invocable_v<const EqT&, const KeyT&, const K&>)
            return _key_equal(stored, key);
        else
            return _key_equal(stored, static_cast<KeyT>(key));
    }

    // Hash with an explicit hasher, so a rebuild loop can hold it in a local instead of
    // reloading the member on every element (the loop's stores can alias `_hasher`).
    template <typename K> [[nodiscard]] static uint64_t hash_key_with(const HashT& hash_fn, const K& key) {
        const uint64_t h = hash_of(hash_fn, key);
        // A single-multiply MUM finalizer (hash_int) gives every key bit a
        // path to every hash bit.  Without it, keys that differ only in bits
        // 16..31 (multiples of 65536, say) would share a fingerprint byte, and
        // each probe would compare all sixteen slots.  A hasher that already
        // avalanches is left alone.
        if constexpr (detail::is_avalanching_v<HashT>)
            return h;
        return detail::hash_int(h);
    }

    template <typename K> [[nodiscard]] uint64_t hash_key(const K& key) const { return hash_key_with(_hasher, key); }

    [[nodiscard]] static uint64_t home_of(uint64_t hash, size_type mask) noexcept {
        // hash_int leaves the high bits correlated for consecutive integers.
        // Fold the low bits into the home index without another finalizer; the
        // fingerprint and overflow class still use the original low byte.
        const uint32_t mixed = static_cast<uint32_t>(hash) ^ static_cast<uint32_t>(hash >> 32);
        return mixed & static_cast<uint32_t>(mask);
    }

    // ------------------------------------------------------------------
    // capacity helpers
    // ------------------------------------------------------------------
    /// The insert path tests this once per element, so the value is kept
    /// precomputed instead of being derived from the float load factor there.
    [[nodiscard]] size_type max_filled() const noexcept { return _max_filled; }

    void refresh_max_filled() noexcept {
        const uint32_t scale = static_cast<uint32_t>(_max_load_factor * 65536.0f);
        _max_filled = static_cast<size_type>((static_cast<uint64_t>(_num_groups) * GROUP_SIZE * scale) >> 16);
    }

    [[nodiscard]] size_type groups_for(size_type n) const {
        size_type groups = 1;
        const double needed = static_cast<double>(n) / static_cast<double>(_max_load_factor);
        constexpr size_type kMaxGroups = size_type(1) << 27;
        while (static_cast<double>(groups) * static_cast<double>(GROUP_SIZE) < needed && groups < kMaxGroups)
            groups <<= 1;
        return groups;
    }

    static constexpr std::size_t round_up(std::size_t n, std::size_t align) noexcept {
        return (n + align - 1) / align * align;
    }

    /// Bytes the index occupies inside the arena, padded so the value buffer
    /// behind it starts on a `value_type` boundary.
    static constexpr std::size_t index_bytes(size_type groups) noexcept {
        return round_up(sizeof(group_block) * static_cast<std::size_t>(groups), alignof(value_type));
    }

    /// How many keys of hash class `cls` probed past this group.  Zero means no
    /// such key can be further along, so a miss may stop here.
    static EMH9_FORCEINLINE uint8_t overflow_of(const group_block& block, uint8_t cls) noexcept {
        return block.overflows[cls];
    }

    /// Record that a key of `cls` probed past `block` (saturating).
    static EMH9_FORCEINLINE void mark_overflow(group_block& block, uint8_t cls) noexcept {
        uint8_t& count = block.overflows[cls];
        if (count != OVERFLOW_SATURATED)
            ++count;
    }

    /// Undo one mark_overflow.  A saturated counter stays saturated so the miss
    /// bound can only over-estimate, never under-estimate.
    static EMH9_FORCEINLINE void unmark_overflow(group_block& block, uint8_t cls) noexcept {
        uint8_t& count = block.overflows[cls];
        if (count != 0 && count != OVERFLOW_SATURATED)
            --count;
    }

    /// Decrement the counters of every group a key probed past on its way from
    /// `home` to `group` (the landing group itself is excluded).
    static EMH9_FORCEINLINE void unmark_path(group_block* blocks, size_type groups, size_type mask, uint8_t cls,
                                             uint32_t home, uint32_t group) noexcept {
        uint32_t g = home;
        uint32_t step = 0;
        for (size_type visited = 0; visited < groups && g != group; ++visited) {
            unmark_overflow(blocks[g], cls);
            g = (g + (++step)) & static_cast<uint32_t>(mask);
        }
    }

    static constexpr std::size_t arena_units(size_type groups, size_type cap) noexcept {
        const std::size_t bytes = index_bytes(groups) + sizeof(value_type) * static_cast<std::size_t>(cap);
        return (bytes + sizeof(arena_unit) - 1) / sizeof(arena_unit);
    }

    static value_type* pairs_in(char* base, size_type groups) noexcept {
        return reinterpret_cast<value_type*>(base + index_bytes(groups));
    }

    /// True when the index and the values are allocated separately.  It is a
    /// pure function of the stored shape, so deallocation can recover the mode
    /// from `_num_groups` and `_capacity`; a threshold of 0 forces the split.
    static constexpr bool split_storage(size_type groups, size_type cap) noexcept {
        return EMH9_SPLIT_THRESHOLD == 0 || index_bytes(groups) + sizeof(value_type) * static_cast<std::size_t>(cap) >
                                                static_cast<std::size_t>(EMH9_SPLIT_THRESHOLD);
    }

    group_block* allocate_index(size_type groups) {
        IndexAlloc alloc(_alloc);
        return IndexAllocTraits::allocate(alloc, groups);
    }

    void deallocate_index(group_block* blocks, size_type groups) noexcept {
        if (blocks) {
            IndexAlloc alloc(_alloc);
            IndexAllocTraits::deallocate(alloc, blocks, groups);
        }
    }

    value_type* allocate_pairs(size_type cap) {
        PairAlloc alloc(_alloc);
        return PairAllocTraits::allocate(alloc, cap);
    }

    void deallocate_pairs(value_type* pairs, size_type cap) noexcept {
        if (pairs) {
            PairAlloc alloc(_alloc);
            PairAllocTraits::deallocate(alloc, pairs, cap);
        }
    }

    char* allocate_arena(size_type groups, size_type cap) {
        ArenaAlloc alloc(_alloc);
        return reinterpret_cast<char*>(ArenaAllocTraits::allocate(alloc, arena_units(groups, cap)));
    }

    void deallocate_arena(char* base, size_type groups, size_type cap) noexcept {
        if (base) {
            ArenaAlloc alloc(_alloc);
            ArenaAllocTraits::deallocate(alloc, reinterpret_cast<arena_unit*>(base), arena_units(groups, cap));
        }
    }

    void release_storage(group_block* blocks, value_type* pairs, size_type groups, size_type cap) noexcept {
        if (split_storage(groups, cap)) {
            deallocate_index(blocks, groups);
            deallocate_pairs(pairs, cap);
        } else {
            deallocate_arena(reinterpret_cast<char*>(blocks), groups, cap);
        }
    }

    uint32_t* allocate_coords(size_type cap) {
        if (cap == 0)
            return nullptr;
        CoordAlloc alloc(_alloc);
        return CoordAllocTraits::allocate(alloc, cap);
    }

    void deallocate_coords(uint32_t* coords, size_type cap) noexcept {
        if (coords) {
            CoordAlloc alloc(_alloc);
            CoordAllocTraits::deallocate(alloc, coords, cap);
        }
    }

    EMH9_FORCEINLINE void set_coord(size_type idx, uint32_t g, uint32_t slot) {
        _coords[idx] = static_cast<uint32_t>(g * GROUP_SIZE + slot);
    }

    void destroy_all() noexcept {
        if (_pairs) {
            for (size_type i = 0; i < _num_filled; ++i)
                _pairs[i].~value_type();
        }
        release_storage(_blocks, _pairs, _num_groups, _capacity);
        _pairs = nullptr;
        _blocks = nullptr;
        if constexpr (kEraseCoord) {
            deallocate_coords(_coords, _capacity);
        }
        _coords = nullptr;
        _last_meta = INVALID;
        _num_filled = _capacity = _num_groups = _mask = _max_filled = 0;
    }

    // Take ownership of other's storage. The caller must have destroyed this
    // table's contents and ensured the allocators are compatible.
    void steal_from(HashMap& other) noexcept {
        _hasher = std::move(other._hasher);
        _key_equal = std::move(other._key_equal);
        _pairs = other._pairs;
        _blocks = other._blocks;
        _coords = other._coords;
        _last_meta = other._last_meta;
        _num_filled = other._num_filled;
        _capacity = other._capacity;
        _num_groups = other._num_groups;
        _mask = other._mask;
        _max_filled = other._max_filled;
        _max_load_factor = other._max_load_factor;
        other._pairs = nullptr;
        other._blocks = nullptr;
        other._coords = nullptr;
        other._last_meta = INVALID;
        other._num_filled = other._capacity = other._num_groups = other._mask = other._max_filled = 0;
    }

    // Move elements from other into storage allocated with this table's
    // allocator. Used by move assignment when the allocators differ and do not
    // propagate.
    void move_from(HashMap& other) {
        destroy_all();
        _hasher = std::move(other._hasher);
        _key_equal = std::move(other._key_equal);
        _max_load_factor = other._max_load_factor;
        if (other._num_filled == 0) {
            other.destroy_all();
            return;
        }

        const size_type groups = other._num_groups;
        const size_type cap = other._capacity;
        const bool split = split_storage(groups, cap);
        char* base = nullptr;
        group_block* blocks = nullptr;
        value_type* pairs = nullptr;
        [[maybe_unused]] uint32_t* coords = nullptr;
        if (split) {
            blocks = allocate_index(groups);
            pairs = allocate_pairs(cap);
        } else {
            base = allocate_arena(groups, cap);
            blocks = reinterpret_cast<group_block*>(base);
            pairs = pairs_in(base, groups);
        }
        if constexpr (kEraseCoord) {
            coords = allocate_coords(cap);
        }

        PairAlloc alloc(_alloc);
        for (size_type i = 0; i < other._num_filled; ++i)
            emh_construct_noexcept([&] { PairAllocTraits::construct(alloc, pairs + i, std::move(other._pairs[i])); });

        _blocks = blocks;
        _pairs = pairs;
        _capacity = cap;
        _num_groups = groups;
        _coords = coords;
        std::memcpy(_blocks, other._blocks, sizeof(group_block) * groups);
        if constexpr (kEraseCoord) {
            if (other._coords)
                std::memcpy(_coords, other._coords, sizeof(uint32_t) * other._num_filled);
        }
        _mask = other._mask;
        _num_filled = other._num_filled;
        _last_meta = other._last_meta;
        refresh_max_filled();
        other.destroy_all();
    }

    /// Clone the storage of `other` verbatim.  The index is self-contained: the
    /// fingerprints come from the (copied) hasher and the stored indices are
    /// positions inside the value buffer, so no element has to be hashed or
    /// probed again.  This is what keeps `copy = O(n) memcpy` instead of
    /// `O(n)` re-insertions.
    void clone_from(const HashMap& other) {
        if (other._num_filled == 0) {
            destroy_all();
            return;
        }

        // Reuse this table's buffers when they already have the right shape:
        // repeated assignments then skip the allocator and the page faults.
        const bool reuse = _pairs != nullptr && _blocks != nullptr && _num_groups == other._num_groups &&
                           _capacity >= other._num_filled;
        if (reuse) {
            for (size_type i = 0; i < _num_filled; ++i)
                _pairs[i].~value_type();
            _num_filled = 0;
        } else {
            destroy_all();
        }

        const size_type groups = other._num_groups;
        const size_type cap = other._capacity;
        const bool split = split_storage(groups, cap);
        char* base = nullptr;
        group_block* blocks = _blocks;
        value_type* pairs = _pairs;
        [[maybe_unused]] uint32_t* coords = _coords;
        if (!reuse) {
            if (split) {
                blocks = allocate_index(groups);
                pairs = allocate_pairs(cap);
            } else {
                base = allocate_arena(groups, cap);
                blocks = reinterpret_cast<group_block*>(base);
                pairs = pairs_in(base, groups);
            }
            if constexpr (kEraseCoord) {
                coords = allocate_coords(cap);
            }
        }
        // With the default allocator a trivially copyable value has a
        // non-throwing copy and no allocator-specific construct hook, so the
        // dense value vector can be copied in one memcpy.  Custom allocators
        // keep the element-wise construction path.
        constexpr bool kMemcpyValues =
            std::is_trivially_copyable<value_type>::value && std::is_same<PairAlloc, std::allocator<value_type>>::value;
        if constexpr (kMemcpyValues) {
            if (other._num_filled)
                std::memcpy(static_cast<void*>(pairs), static_cast<const void*>(other._pairs),
                            sizeof(value_type) * other._num_filled);
        } else {
            PairAlloc alloc(_alloc);
            for (size_type i = 0; i < other._num_filled; ++i)
                emh_construct_noexcept([&] { PairAllocTraits::construct(alloc, pairs + i, other._pairs[i]); });
        }

        if (!reuse) {
            _blocks = blocks;
            _pairs = pairs;
            _capacity = cap;
            _num_groups = groups;
            _coords = coords;
        }
        std::memcpy(_blocks, other._blocks, sizeof(group_block) * groups);
        if constexpr (kEraseCoord) {
            if (other._coords)
                std::memcpy(_coords, other._coords, sizeof(uint32_t) * other._num_filled);
        }
        _mask = other._mask;
        _num_filled = other._num_filled;
        _last_meta = other._last_meta;
        refresh_max_filled();
    }

    /// Move the whole table into fresh storage.  `groups` and `cap` describe
    /// the new shape; `keep_index` copies the unchanged index (only the value
    /// buffer changed size) instead of rebuilding it from the moved values.
    void relocate(size_type groups, size_type cap, bool keep_index) {
        const bool split = split_storage(groups, cap);
        char* const base = split ? nullptr : allocate_arena(groups, cap);
        group_block* const nb = split ? allocate_index(groups) : reinterpret_cast<group_block*>(base);
        value_type* const np = split ? allocate_pairs(cap) : pairs_in(base, groups);
        [[maybe_unused]] uint32_t* nc = nullptr;
        if constexpr (kEraseCoord)
            nc = allocate_coords(cap);

        // Keep the old table's pointer/count/hasher in locals: the loop stores into the new
        // table, so with reads through `this` the compiler has to assume the stores may alias
        // `_pairs` / `_num_filled` / `_hasher` and reload them on every element.
        value_type* const op = _pairs;
        const size_type n_filled = _num_filled;
        const HashT& hash_fn = _hasher;

        // Trivially copyable values can move in bulk; the element loop cannot be turned into a
        // memcpy by the compiler because the two buffers may overlap from its point of view.
        if constexpr (std::is_trivially_copyable<value_type>::value) {
            if (n_filled)
                std::memcpy(static_cast<void*>(np), static_cast<const void*>(op), n_filled * sizeof(value_type));
        } else {
            for (size_type i = 0; i < n_filled; ++i)
                emh_construct_noexcept(
                    [&] { new (static_cast<void*>(np + i)) value_type(std::move_if_noexcept(op[i])); });
        }

        const size_type nmask = groups - 1;
        if (keep_index) {
            if (_num_groups)
                std::memcpy(nb, _blocks, sizeof(group_block) * _num_groups);
            if constexpr (kEraseCoord) {
                if (n_filled)
                    std::memcpy(nc, _coords, sizeof(uint32_t) * n_filled);
            }
        } else {
            std::memset(nb, 0, sizeof(group_block) * groups);
            // Pipelined reindex: keep the next 16 hashes ready and issue the destination-group
            // prefetch 16 elements ahead, so the random access into the fresh block array (and
            // its page-table walk) overlaps the current placement instead of stalling it.
            constexpr size_type kPipe = 16;
            uint64_t ring[kPipe];
            const size_type depth = n_filled < kPipe ? n_filled : kPipe;
            for (size_type i = 0; i < depth; ++i)
                ring[i] = hash_key_with(hash_fn, np[i].first);

            for (size_type idx = 0; idx < n_filled; ++idx) {
                const uint64_t h = ring[idx & (kPipe - 1)];
                const size_type ahead = idx + kPipe;
                if (ahead < n_filled) {
                    const uint64_t nh = hash_key_with(hash_fn, np[ahead].first);
                    ring[ahead & (kPipe - 1)] = nh;
                    detail::prefetch_group(nb + home_of(nh, nmask));
                }
                place_index(nb, groups, nmask, h, idx, nc);
            }
        }

        if (op) {
            for (size_type i = 0; i < n_filled; ++i)
                op[i].~value_type();
        }
        release_storage(_blocks, op, _num_groups, _capacity);
        if constexpr (kEraseCoord) {
            deallocate_coords(_coords, _capacity);
            _coords = nc;
        }

        _blocks = nb;
        _pairs = np;
        _capacity = cap;
        _num_groups = groups;
        _mask = nmask;
        _last_meta = INVALID;
        refresh_max_filled();
    }

    /// Same group count, different value capacity: the index stays valid, only
    /// its storage moves, so it is copied rather than rebuilt.
    void reallocate_pairs(size_type cap) { relocate(_num_groups, cap, true); }

    /// Rebuild the index for a different group count.  The values move with it.
    void rebuild_at(size_type groups) { relocate(groups, _capacity, false); }

    void grow_groups(size_type groups) {
        if (groups <= _num_groups)
            return;
        set_groups(groups);
    }

    /// Switch to `groups` groups, growing the value buffer to match.  One
    /// relocation covers both the index and the values.
    void set_groups(size_type groups) {
        const size_type needed = groups * GROUP_SIZE;
        relocate(groups, needed > _capacity ? needed : _capacity, false);
    }

    /// Insert `idx` into a freshly zeroed index, counting every full group the
    /// key probed past.
    static void place_index(group_block* blocks, size_type groups, size_type mask, uint64_t hash, size_type idx,
                            uint32_t* coords) {
        const uint8_t fp = detail::fingerprint(hash);
        const uint8_t cls = static_cast<uint8_t>(hash) & 7;
        const uint32_t home = static_cast<uint32_t>(home_of(hash, mask));
        uint32_t g = home;
        uint32_t step = 0;
        for (size_type visited = 0; visited < groups; ++visited) {
            group_block& b = blocks[g];
            const uint32_t empties = detail::match_byte(b.fingerprints, 0);
            if (empties) {
                const uint32_t i = detail::ctz32(empties);
                b.fingerprints[i] = fp;
                b.index[i] = static_cast<uint32_t>(idx);
                if constexpr (kEraseCoord)
                    coords[idx] = static_cast<uint32_t>(g * GROUP_SIZE + i);
                return;
            }
            mark_overflow(b, cls);
            g = (g + (++step)) & static_cast<uint32_t>(mask);
        }
    }

    // ------------------------------------------------------------------
    // lookup core
    // ------------------------------------------------------------------
    /// Lookup that returns the dense value index (or INVALID).  Separate from
    /// find_slot so find() loads the index exactly once and the whole probe can
    /// be inlined; find_slot is kept for erase, which needs (group, slot).
    template <typename K> EMH9_FORCEINLINE size_type index_of(uint64_t hash, const K& key) const {
        uint32_t group, slot;
        return index_of(hash, key, group, slot);
    }

    /// As above, and also returns the coordinates of the index slot holding the
    /// value, so that a following erase does not have to probe for it again.
    /// Callers that only need the value index let the two stores be removed.
    template <typename K>
    EMH9_NOINLINE size_type index_of_far(uint64_t hash, const K& key, uint32_t home, uint32_t fw, uint32_t& group_out,
                                         uint32_t& slot_out) const {
        const uint8_t cls = static_cast<uint8_t>(hash) & 7;
        uint32_t g = home;
        uint32_t step = 0;
        for (size_type visited = 1; visited < _num_groups; ++visited) {
            g = (g + (++step)) & static_cast<uint32_t>(_mask);
            const group_block& b = _blocks[g];
            detail::prefetch_group(&b);
            uint32_t mask = detail::match_fingerprint(b.fingerprints, fw);
            while (mask) {
                const uint32_t i = detail::ctz32(mask);
                mask &= mask - 1;
                const size_type idx = b.index[i];
                if (EMH_LIKELY(eq_key(_pairs[idx].first, key))) {
                    group_out = g;
                    slot_out = i;
                    return idx;
                }
            }
            // No key of this class probed past this group.
            if (overflow_of(b, cls) == 0)
                return INVALID;
        }
        return INVALID;
    }

    template <typename K>
    EMH9_FORCEINLINE size_type index_of(uint64_t hash, const K& key, uint32_t& group_out, uint32_t& slot_out) const {
        if (EMH_UNLIKELY(_num_groups == 0))
            return INVALID;

        const uint32_t fw = detail::fingerprint_words[static_cast<uint8_t>(hash)];
        const uint32_t home = static_cast<uint32_t>(home_of(hash, _mask));

        // Hit path: probe the home group before touching the probe bound, so a
        // key that never overflowed costs neither the reach load nor its shift.
        const group_block& hb = _blocks[home];
        detail::prefetch_group(&hb);
        uint32_t mask = detail::match_fingerprint(hb.fingerprints, fw);
        while (mask) {
            const uint32_t i = detail::ctz32(mask);
            mask &= mask - 1;
            const size_type idx = hb.index[i];
            if (EMH_LIKELY(eq_key(_pairs[idx].first, key))) {
                group_out = home;
                slot_out = i;
                return idx;
            }
        }

        // Miss in the home group: if no key of this class probed past it, the
        // key cannot be further along.
        const uint8_t cls = static_cast<uint8_t>(hash) & 7;
        if (overflow_of(hb, cls) == 0)
            return INVALID;

        if constexpr (detail::key_compare_is_call_v<std::decay_t<K>>) {
            return index_of_far(hash, key, home, fw, group_out, slot_out);
        } else {
            uint32_t g = home;
            uint32_t step = 0;
            for (size_type visited = 1; visited < _num_groups; ++visited) {
                g = (g + (++step)) & static_cast<uint32_t>(_mask);
                const group_block& b = _blocks[g];
                detail::prefetch_group(&b);
                mask = detail::match_fingerprint(b.fingerprints, fw);
                while (mask) {
                    const uint32_t i = detail::ctz32(mask);
                    mask &= mask - 1;
                    const size_type idx = b.index[i];
                    if (EMH_LIKELY(eq_key(_pairs[idx].first, key))) {
                        group_out = g;
                        slot_out = i;
                        return idx;
                    }
                }
                // No key of this class probed past this group.
                if (overflow_of(b, cls) == 0)
                    return INVALID;
            }
            return INVALID;
        }
    }

    template <typename K>
    EMH9_NOINLINE bool find_slot_far(uint64_t hash, const K& key, uint32_t home, uint32_t fw, uint32_t& group_out,
                                     uint32_t& slot_out) const {
        const uint8_t cls = static_cast<uint8_t>(hash) & 7;
        uint32_t g = home;
        uint32_t step = 0;
        for (size_type visited = 1; visited < _num_groups; ++visited) {
            g = (g + (++step)) & static_cast<uint32_t>(_mask);
            const group_block& b = _blocks[g];
            detail::prefetch_group(&b);
            uint32_t mask = detail::match_fingerprint(b.fingerprints, fw);
            while (mask) {
                const uint32_t i = detail::ctz32(mask);
                mask &= mask - 1;
                const size_type idx = b.index[i];
                if (EMH_LIKELY(eq_key(_pairs[idx].first, key))) {
                    group_out = g;
                    slot_out = i;
                    return true;
                }
            }
            // No key of this class probed past this group.
            if (overflow_of(b, cls) == 0)
                return false;
        }
        return false;
    }

    template <typename K>
    EMH9_FORCEINLINE bool find_slot(uint64_t hash, const K& key, uint32_t& group_out, uint32_t& slot_out) const {
        if (EMH_UNLIKELY(_num_groups == 0))
            return false;

        const uint32_t fw = detail::fingerprint_words[static_cast<uint8_t>(hash)];
        const uint32_t home = static_cast<uint32_t>(home_of(hash, _mask));

        // Hit path: home group only, without the probe bound.
        const group_block& hb = _blocks[home];
        detail::prefetch_group(&hb);
        uint32_t mask = detail::match_fingerprint(hb.fingerprints, fw);
        while (mask) {
            const uint32_t i = detail::ctz32(mask);
            mask &= mask - 1;
            const size_type idx = hb.index[i];
            if (EMH_LIKELY(eq_key(_pairs[idx].first, key))) {
                group_out = home;
                slot_out = i;
                return true;
            }
        }

        const uint8_t cls = static_cast<uint8_t>(hash) & 7;
        if (overflow_of(hb, cls) == 0)
            return false;

        if constexpr (detail::key_compare_is_call_v<std::decay_t<K>>) {
            return find_slot_far(hash, key, home, fw, group_out, slot_out);
        } else {
            uint32_t g = home;
            uint32_t step = 0;
            for (size_type visited = 1; visited < _num_groups; ++visited) {
                g = (g + (++step)) & static_cast<uint32_t>(_mask);
                const group_block& b = _blocks[g];
                detail::prefetch_group(&b);
                mask = detail::match_fingerprint(b.fingerprints, fw);
                while (mask) {
                    const uint32_t i = detail::ctz32(mask);
                    mask &= mask - 1;
                    const size_type idx = b.index[i];
                    if (EMH_LIKELY(eq_key(_pairs[idx].first, key))) {
                        group_out = g;
                        slot_out = i;
                        return true;
                    }
                }
                // No key of this class probed past this group.
                if (overflow_of(b, cls) == 0)
                    return false;
            }
            return false;
        }
    }

    /// Locate the index slot holding value index `idx`, comparing index entries
    /// only.  The dense array is never touched, so a probe costs no second
    /// cache line.  Used by erase, where the value index is already known.
    EMH9_FORCEINLINE void slot_of_value(uint64_t hash, size_type value_idx, uint32_t& group_out,
                                        uint32_t& slot_out) const {
#if defined(EMH9_ERASE_STATS)
        ++detail::erase_stats::slot_probes;
#endif
        const uint32_t fw = detail::fingerprint_words[static_cast<uint8_t>(hash)];
        const uint32_t home = static_cast<uint32_t>(home_of(hash, _mask));

        // Hit path: home group only, without the probe bound.
        const group_block& hb = _blocks[home];
        uint32_t mask = detail::match_fingerprint(hb.fingerprints, fw);
        while (mask) {
            const uint32_t i = detail::ctz32(mask);
            mask &= mask - 1;
            if (hb.index[i] == value_idx) {
                group_out = home;
                slot_out = i;
                return;
            }
        }

        const uint8_t cls = static_cast<uint8_t>(hash) & 7;
        if (overflow_of(hb, cls) == 0) {
            group_out = INVALID;
            return;
        }

        uint32_t g = home;
        uint32_t step = 0;
        for (size_type visited = 1; visited < _num_groups; ++visited) {
            g = (g + (++step)) & static_cast<uint32_t>(_mask);
            const group_block& b = _blocks[g];
            mask = detail::match_fingerprint(b.fingerprints, fw);
            while (mask) {
                const uint32_t i = detail::ctz32(mask);
                mask &= mask - 1;
                if (b.index[i] == value_idx) {
                    group_out = g;
                    slot_out = i;
                    return;
                }
            }
            if (overflow_of(b, cls) == 0)
                break;
        }
        group_out = INVALID; // unreachable for a live value index
    }

    /// Remove every dense value's index slot without moving values.  Unlike
    /// erase_slot(), this never swaps the tail: values are being walked in
    /// order and are all about to be destroyed.  On failure the index may be
    /// partially cleared and its counters partially decremented; the caller
    /// must reset all groups before using the table again.
    [[nodiscard]] bool clear_slots_for_clear(size_type n) {
        group_block* const blocks = _blocks;
        value_type* const pairs = _pairs;
        const HashT& hash_fn = _hasher;
        const size_type groups = _num_groups;
        const uint32_t mask = _mask;
        size_type budget = groups;

        for (size_type value_idx = 0; value_idx < n; ++value_idx) {
            uint64_t h = static_cast<uint64_t>(hash_fn(pairs[value_idx].first));
            if constexpr (!detail::is_avalanching_v<HashT>)
                h = detail::hash_int(h);
            const uint32_t fw = detail::fingerprint_words[static_cast<uint8_t>(h)];
            const uint8_t cls = static_cast<uint8_t>(h) & 7;
            uint32_t g = static_cast<uint32_t>(home_of(h, mask));
            uint32_t step = 0;

            while (true) {
                if (budget == 0)
                    return false;
                --budget;

                group_block& b = blocks[g];
                uint32_t lanes = detail::match_fingerprint(b.fingerprints, fw);
                bool found = false;
                while (lanes) {
                    const uint32_t i = detail::ctz32(lanes);
                    lanes &= lanes - 1;
                    if (b.index[i] == value_idx) {
                        b.fingerprints[i] = 0;
                        found = true;
                        break;
                    }
                }
                if (found)
                    break;

                // This value's insertion counted itself in every group before
                // its landing group.  Zero or saturated counters cannot be
                // repaired safely here, so let the caller reset everything.
                uint8_t& passed = b.overflows[cls];
                if (passed == 0 || passed == OVERFLOW_SATURATED)
                    return false;
                --passed;
                g = (g + (++step)) & mask;
            }
        }
        return true;
    }

    // ------------------------------------------------------------------
    // insert core
    // ------------------------------------------------------------------
    /// Where an element ended up: its position in the value array, the index
    /// slot that points at it, and whether it was inserted (as opposed to found
    /// on the overflow probe).  Sixteen bytes, so it comes back in registers.
    struct slot_pos {
        uint32_t group;
        uint32_t slot;
        size_type idx;
        bool inserted;
    };

    /// Insert or find.  The home group is probed inline because that is where
    /// almost every hit, and almost every free slot, is; only a key that has
    /// overflowed leaves the small hot path.
    ///
    /// WithPos selects the result: `true` builds the iterator of the public
    /// insert API, `false` returns just the element, which keeps operator[]
    /// from materialising a 24-byte pair that has to travel through memory.
    template <bool WithPos, typename K, typename Ctor>
    EMH9_FORCEINLINE auto insert_core(uint64_t hash, const K& key, Ctor&& construct_value)
        -> std::conditional_t<WithPos, std::pair<iterator, bool>, value_type*> {
        using result_type = std::conditional_t<WithPos, std::pair<iterator, bool>, value_type*>;

        const uint32_t home = static_cast<uint32_t>(home_of(hash, _mask));
        const uint8_t fp = detail::fingerprint(hash);
        const uint8_t cls = static_cast<uint8_t>(hash) & 7;

        // Empty table: no group to probe.  Growth happens on the insertion
        // path below, not before a lookup that might turn out to be a hit.
        if (EMH_UNLIKELY(_num_groups == 0)) {
            if (_num_filled + 1 > max_filled())
                grow_groups(1);
            const slot_pos p = insert_impl_far(hash, home, fp, key, construct_value);
            if constexpr (WithPos)
                return result_type(iterator(_pairs + p.idx, p.group, p.slot), p.inserted);
            else
                return _pairs + p.idx;
        }

        const group_block& hb = _blocks[home];
        detail::prefetch_group(&hb);
        // The insert path stores `fp` anyway, so broadcast that byte instead of
        // loading the 4-byte table entry: the compare no longer waits on a load.
        uint32_t mask = detail::match_byte(hb.fingerprints, fp);
        while (mask) {
            const uint32_t i = detail::ctz32(mask);
            mask &= mask - 1;
            const size_type idx = hb.index[i];
            if (EMH_LIKELY(eq_key(_pairs[idx].first, key))) {
                if constexpr (WithPos)
                    return result_type(iterator(_pairs + idx, home, i), false);
                else
                    return _pairs + idx;
            }
        }

        // No key of this class probed past the group, so the key is absent.
        // The load-factor check lives here rather than before the probe: a
        // hit at the boundary must not rehash (and invalidate iterators).
        if (_num_filled + 1 <= max_filled() && overflow_of(hb, cls) == 0) {
            const uint32_t empties = detail::match_byte(hb.fingerprints, 0);
            if (empties) {
                const uint32_t slot = detail::ctz32(empties);
                construct_value(_pairs + _num_filled);
                group_block& t = _blocks[home];
                t.fingerprints[slot] = fp;
                t.index[slot] = _num_filled;
                if constexpr (kEraseCoord)
                    set_coord(_num_filled, home, slot);
                _last_meta = static_cast<uint32_t>(home * GROUP_SIZE + slot);
                ++_num_filled;
                if constexpr (WithPos)
                    return result_type(iterator(_pairs + (_num_filled - 1), home, slot), true);
                else
                    return _pairs + (_num_filled - 1);
            }
        }

        const slot_pos p = insert_impl_far(hash, home, fp, key, construct_value);
        if constexpr (WithPos)
            return result_type(iterator(_pairs + p.idx, p.group, p.slot), p.inserted);
        else
            return _pairs + p.idx;
    }

    template <typename K, typename Ctor>
    EMH9_FORCEINLINE std::pair<iterator, bool> insert_impl(uint64_t hash, const K& key, Ctor&& construct_value) {
        return insert_core<true>(hash, key, std::forward<Ctor>(construct_value));
    }

    /// Cold half of insert_core: the key overflowed its home group.
    template <typename K, typename Ctor>
    EMH9_NOINLINE slot_pos insert_impl_far(uint64_t hash, uint32_t home, uint8_t fp, const K& key,
                                           Ctor& construct_value) {
        const uint8_t cls = static_cast<uint8_t>(hash) & 7;
        // insert_core already probed the home group (or the table was just
        // created empty), so only continue past it when the home group reports
        // an overflow for this hash class.
        if (overflow_of(_blocks[home], cls) != 0) {
            uint32_t g = home;
            uint32_t step = 0;
            for (size_type visited = 1; visited < _num_groups; ++visited) {
                g = (g + (++step)) & static_cast<uint32_t>(_mask);
                const group_block& b = _blocks[g];
                detail::prefetch_group(&b);
                uint32_t mask = detail::match_byte(b.fingerprints, fp);
                while (mask) {
                    const uint32_t i = detail::ctz32(mask);
                    mask &= mask - 1;
                    const size_type idx = b.index[i];
                    if (eq_key(_pairs[idx].first, key)) {
#if EMH9_HOME_RELOCATE
                        if (g != home) {
                            const uint32_t lane = relocate_home(home, g, i);
                            if (lane != static_cast<uint32_t>(INVALID))
                                return {home, lane, idx, false};
                        }
#endif
                        return {g, i, idx, false};
                    }
                }
                // No key of this class probed past this group, so the key
                // cannot be further along the sequence.
                if (overflow_of(b, cls) == 0)
                    break;
            }
        }

        // Known absent: place it at the first group with a free slot, counting
        // the full groups it probes past.
        uint32_t placed_g = 0, placed_i = 0;
        const size_type idx = insert_new(hash, construct_value, placed_g, placed_i);
        return {placed_g, placed_i, idx, true};
    }

    template <typename V> EMH_INLINE std::pair<iterator, bool> insert_value(V&& value) {
        const uint64_t h = hash_key(value.first);
        return insert_impl(h, value.first, [&](value_type* p) {
            emh_construct_noexcept([&] { new (static_cast<void*>(p)) value_type(std::forward<V>(value)); });
        });
    }

    /// Place an element whose key is known to be absent: probe from the home
    /// group to the first group with a free slot, recording how far its home
    /// group has to reach.  No key comparison is done, so a duplicate would
    /// break the index.
    template <typename Ctor> size_type insert_new(uint64_t hash, Ctor&& construct_value) {
        uint32_t group, slot;
        return insert_new(hash, std::forward<Ctor>(construct_value), group, slot);
    }

    /// As above, and also reports the coordinates of the slot it filled.
    template <typename Ctor>
    size_type insert_new(uint64_t hash, Ctor&& construct_value, uint32_t& group_out, uint32_t& slot_out) {
        if (_num_filled + 1 > max_filled())
            grow_groups(_num_groups ? _num_groups * 2 : 1);

        const uint8_t fp = detail::fingerprint(hash);
        const uint8_t cls = static_cast<uint8_t>(hash) & 7;
        const uint32_t home = static_cast<uint32_t>(home_of(hash, _mask));
        uint32_t g = home;
        uint32_t step = 0;
        for (size_type visited = 0; visited < _num_groups; ++visited) {
            group_block& b = _blocks[g];
            const uint32_t empties = detail::match_byte(b.fingerprints, 0);
            if (empties) {
                const uint32_t i = detail::ctz32(empties);
                construct_value(_pairs + _num_filled);
                b.fingerprints[i] = fp;
                b.index[i] = _num_filled;
                if constexpr (kEraseCoord)
                    set_coord(_num_filled, g, i);
                _last_meta = static_cast<uint32_t>(g * GROUP_SIZE + i);
                group_out = g;
                slot_out = i;
                return _num_filled++;
            }
            mark_overflow(b, cls);
            g = (g + (++step)) & static_cast<uint32_t>(_mask);
        }
        return INVALID; // unreachable: the load factor stays below 1
    }

    // ------------------------------------------------------------------
    // erase core
    // ------------------------------------------------------------------
    template <typename K> EMH_INLINE size_type erase_key(uint64_t hash, const K& key) {
        if constexpr (!kEraseCoord && detail::key_compare_is_call_v<std::decay_t<key_type>>) {
            // For keys with a call-compare (e.g. std::string) hash the tail key
            // before probing: that load is independent of the probe below, so
            // one stall pays for both (same as erase(iterator)).
            const bool have_last_meta = _last_meta != INVALID;
            uint64_t moved_hash = 0;
            if (!have_last_meta && _num_filled)
                moved_hash = hash_key(_pairs[_num_filled - 1].first);
            uint32_t g, i;
            if (!find_slot(hash, key, g, i))
                return 0;
            const size_type last = _num_filled - 1;
            uint32_t moved_g = 0, moved_i = 0;
            if (_blocks[g].index[i] != last) {
                if (have_last_meta) {
                    moved_g = _last_meta / GROUP_SIZE;
                    moved_i = _last_meta % GROUP_SIZE;
                    EMH9_ASSERT(_blocks[moved_g].index[moved_i] == last);
                } else {
                    slot_of_value(moved_hash, last, moved_g, moved_i);
                }
            }
            unmark_path(_blocks, _num_groups, _mask, static_cast<uint8_t>(hash) & 7,
                        static_cast<uint32_t>(home_of(hash, _mask)), g);
            erase_slot(g, i, moved_g, moved_i);
            return 1;
        } else {
            uint32_t g, i;
            if (!find_slot(hash, key, g, i))
                return 0;
            const size_type last = _num_filled - 1;
            uint32_t moved_g = 0, moved_i = 0;
            if (_blocks[g].index[i] != last) {
                if constexpr (kEraseCoord) {
                    // The moved element's slot is recorded, so repointing it is a
                    // read instead of a second hash + probe.
                    const uint32_t c = _coords[last];
                    moved_g = c / GROUP_SIZE;
                    moved_i = c % GROUP_SIZE;
                    EMH9_ASSERT(_blocks[moved_g].index[moved_i] == last);
                } else if (_last_meta != INVALID) {
                    moved_g = _last_meta / GROUP_SIZE;
                    moved_i = _last_meta % GROUP_SIZE;
                    EMH9_ASSERT(_blocks[moved_g].index[moved_i] == last);
                } else {
                    slot_of_value(hash_key(_pairs[last].first), last, moved_g, moved_i);
                }
            }
            // The element no longer probes past the groups it overflowed through.
            unmark_path(_blocks, _num_groups, _mask, static_cast<uint8_t>(hash) & 7,
                        static_cast<uint32_t>(home_of(hash, _mask)), g);
            erase_slot(g, i, moved_g, moved_i);
            return 1;
        }
    }

    /// Free the index slot at (g, i), swap the last value into the hole and
    /// repoint it.  The caller has already located the slot of the moved value
    /// (moved_g, moved_i); it is unused when the removed value already is the
    /// last one.
    EMH9_FORCEINLINE void erase_slot(uint32_t g, uint32_t i, uint32_t moved_g, uint32_t moved_i) {
        group_block* const blocks = _blocks;
        const size_type idx = blocks[g].index[i];
        const size_type last = _num_filled - 1;

        // Erasing the tail removes the recorded element; erasing another slot
        // moves the tail away, so the new tail's slot is unknown either way.
        _last_meta = INVALID;
        blocks[g].fingerprints[i] = 0;

        if (idx != last) {
            _pairs[idx] = std::move(_pairs[last]);
            blocks[moved_g].index[moved_i] = idx;
            if constexpr (kEraseCoord)
                set_coord(idx, moved_g, moved_i);
        }
        _pairs[last].~value_type();
        --_num_filled;
    }

#if EMH9_HOME_RELOCATE
    /// Move a found element back into its (now non-full) home group.
    /// Rare path: the key was found past its home group and home has a free
    /// slot.  Kept out of line so the inlined probe stays small.  Returns the
    /// slot it moved the entry to, or INVALID when nothing moved.
    EMH9_NOINLINE uint32_t relocate_home(uint32_t home, uint32_t g, uint32_t i) {
        if (g == home || _num_groups <= 1)
            return INVALID;
        group_block* const blocks = _blocks;
        group_block& hb = blocks[home];
        const uint32_t empties = detail::match_byte(hb.fingerprints, 0);
        if (!empties)
            return INVALID;
        const uint32_t e = detail::ctz32(empties);
        // Read both fields before either store, for the same aliasing reason
        // as in erase_slot(): the group base would otherwise be reloaded.
        const uint8_t fp = blocks[g].fingerprints[i];
        const size_type idx = blocks[g].index[i];
        if (_last_meta == static_cast<uint32_t>(g * GROUP_SIZE + i))
            _last_meta = static_cast<uint32_t>(home * GROUP_SIZE + e);
        // The element now sits at home, so it no longer probes past any group.
        unmark_path(blocks, _num_groups, _mask, static_cast<uint8_t>(fp) & 7, home, g);
        hb.fingerprints[e] = fp;
        hb.index[e] = idx;
        if constexpr (kEraseCoord)
            set_coord(idx, home, e);
        blocks[g].fingerprints[i] = 0;
        return e;
    }
#endif
};

template <typename KeyT, typename ValueT, typename HashT = std::hash<KeyT>, typename EqT = std::equal_to<KeyT>,
          typename AllocT = std::allocator<std::pair<KeyT, ValueT>>>
using HashTable9 = HashMap<KeyT, ValueT, HashT, EqT, AllocT>;

} // namespace emhash9
