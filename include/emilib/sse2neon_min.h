// Minimal SSE2 -> NEON compatibility shim for the emilib headers.
//
// include/sse2neon.h is the full upstream SSE2NEON port (~11k lines). The
// emilib tables only need a handful of 8/32-bit integer intrinsics, so this
// file provides exactly that subset and keeps ARM builds from parsing the
// entire upstream header.
//
// emihmap2 uses: _mm_set1_epi8, _mm_set1_epi32, _mm_loadu_si128,
//                _mm_movemask_epi8, _mm_cmpeq_epi8, _mm_cmpgt_epi8
// emihmap3 additionally uses _mm_load_si128; emihmap4 (its SSE2 branch is
// disabled on ARM, but keep the symbols available) uses _mm_setzero_si128 and
// _mm_store_si128. _mm_prefetch/_MM_HINT_* are only reached from MSVC builds.
//
// Semantics follow sse2neon (MIT). Only little-endian ARMv7/ARM64 with NEON
// is supported.

#ifndef EMILIB_SSE2NEON_MIN_H
#define EMILIB_SSE2NEON_MIN_H

#if !defined(__ARM_NEON) && !defined(__ARM_NEON__)
#error "sse2neon_min.h requires NEON support"
#endif

#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "sse2neon_min.h requires a little-endian target"
#endif

#include <arm_neon.h>
#include <stdint.h>

#if defined(_MSC_VER)
#define EMH_SIMD_INLINE static __forceinline
#define EMH_SIMD_ALIGN(x) __declspec(align(x))
#else
#define EMH_SIMD_INLINE static inline __attribute__((always_inline))
#define EMH_SIMD_ALIGN(x) __attribute__((aligned(x)))
#endif

// 128-bit integer vector, matching the SSE type the callers use.
typedef int64x2_t __m128i;

// Element type for the unaligned load (1-byte alignment, like the SSE bounds).
typedef int32_t EMH_SIMD_ALIGN(1) emh_unaligned_int32_t;

// winnt.h may already define these as macros; the enum below needs the names.
#ifdef _MM_HINT_NTA
#undef _MM_HINT_NTA
#undef _MM_HINT_T0
#undef _MM_HINT_T1
#undef _MM_HINT_T2
#endif
enum emh_mm_hint {
    _MM_HINT_NTA = 0, /* L1 + L2, mark non-temporal */
    _MM_HINT_T0 = 1,  /* L1 + L2 */
    _MM_HINT_T1 = 2,  /* L2 only */
    _MM_HINT_T2 = 3,  /* L2 only, mark non-temporal */
};

// Broadcast 8-bit integer w to all 16 lanes.
EMH_SIMD_INLINE __m128i _mm_set1_epi8(signed char w) {
    return vreinterpretq_s64_s8(vdupq_n_s8(w));
}

// Broadcast 32-bit integer i to all 4 lanes.
EMH_SIMD_INLINE __m128i _mm_set1_epi32(int i) {
    return vreinterpretq_s64_s32(vdupq_n_s32(i));
}

// All lanes zero.
EMH_SIMD_INLINE __m128i _mm_setzero_si128(void) {
    return vreinterpretq_s64_s32(vdupq_n_s32(0));
}

// Load 128 bits; the pointer need not be aligned.
EMH_SIMD_INLINE __m128i _mm_loadu_si128(const __m128i* p) {
    return vreinterpretq_s64_s32(vld1q_s32(reinterpret_cast<const emh_unaligned_int32_t*>(p)));
}

// Load 128 bits; the pointer must be 16-byte aligned.
EMH_SIMD_INLINE __m128i _mm_load_si128(const __m128i* p) {
    return vreinterpretq_s64_s32(vld1q_s32(reinterpret_cast<const int32_t*>(p)));
}

// Store 128 bits to a 16-byte aligned pointer.
EMH_SIMD_INLINE void _mm_store_si128(__m128i* p, __m128i a) {
    vst1q_s32(reinterpret_cast<int32_t*>(p), vreinterpretq_s32_s64(a));
}

// Compare packed 8-bit integers for equality (0xFF per matching lane).
// vceqq_s8 returns uint8x16_t, so the result must go through the unsigned
// reinterpret: GCC's arm_neon.h has no implicit vector conversions, unlike
// clang, and vreinterpretq_s64_s8 only takes int8x16_t.
EMH_SIMD_INLINE __m128i _mm_cmpeq_epi8(__m128i a, __m128i b) {
    return vreinterpretq_s64_u8(vceqq_s8(vreinterpretq_s8_s64(a), vreinterpretq_s8_s64(b)));
}

// Compare packed signed 8-bit integers for greater-than (0xFF per true lane).
EMH_SIMD_INLINE __m128i _mm_cmpgt_epi8(__m128i a, __m128i b) {
    return vreinterpretq_s64_u8(vcgtq_s8(vreinterpretq_s8_s64(a), vreinterpretq_s8_s64(b)));
}

// Collect the MSB of each of the 16 bytes into a 16-bit mask.
EMH_SIMD_INLINE int _mm_movemask_epi8(__m128i a) {
    const uint8x16_t input = vreinterpretq_u8_s64(a);
    const uint8x16_t msbs = vshrq_n_u8(input, 7);

#if defined(__aarch64__)
    // Shift every byte left by its bit position within each 8-byte half, then
    // horizontally add. Pairing byte j with byte j+8 lets a single 16-bit ADDV
    // sum both halves at once: lane j = (bit of byte j) | (bit of byte j+8)<<8,
    // so the accumulated h register already holds lo | (hi << 8).
    static const int8_t shift_table[16] = {0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7};
    const uint8x16_t positioned = vshlq_u8(msbs, vld1q_s8(shift_table));
    const uint8x16_t zipped = vzip1q_u8(positioned, vextq_u8(positioned, positioned, 8));
    return static_cast<int>(vaddvq_u16(vreinterpretq_u16_u8(zipped)));
#else
    // ARMv7 has no vaddv: collect bits with shift-right-accumulate instead.
    // vsra(a, a, n) == a + (a >> n) per 64-bit lane, so after shifting the
    // 0/1 MSB bytes right by 7, 14 and 28 bits every bit has been pulled into
    // the low end of its 64-bit lane; lane 0 of each half then holds 8 bits.
    uint64x2_t bits = vreinterpretq_u64_u8(msbs);
    bits = vsraq_n_u64(bits, bits, 7);
    bits = vsraq_n_u64(bits, bits, 14);
    bits = vsraq_n_u64(bits, bits, 28);

    const uint8x16_t output = vreinterpretq_u8_u64(bits);
    return vgetq_lane_u8(output, 0) | (vgetq_lane_u8(output, 8) << 8);
#endif
}

// Prefetch the cache line containing p with the locality given by hint i.
EMH_SIMD_INLINE void _mm_prefetch(const char* p, int i) {
    (void)p;
    (void)i;
#if defined(__GNUC__) || defined(__clang__)
    switch (i) {
    case _MM_HINT_NTA:
        __builtin_prefetch(p, 0, 0);
        break;
    case _MM_HINT_T0:
        __builtin_prefetch(p, 0, 3);
        break;
    case _MM_HINT_T1:
        __builtin_prefetch(p, 0, 2);
        break;
    case _MM_HINT_T2:
        __builtin_prefetch(p, 0, 1);
        break;
    }
#endif
}

#endif // EMILIB_SSE2NEON_MIN_H
