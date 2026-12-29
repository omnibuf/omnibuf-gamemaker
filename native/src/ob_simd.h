#ifndef OMNIBUF_GM_SIMD_H
#define OMNIBUF_GM_SIMD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if (defined(__aarch64__) || defined(_M_ARM64)) && defined(__ARM_NEON)
#define OB_SIMD_NEON 1
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC system_header
#endif
#include <arm_neon.h>
#elif defined(__AVX2__)
#define OB_SIMD_AVX2 1
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC system_header
#endif
#include <immintrin.h>
#elif defined(__x86_64__) || defined(_M_X64) || defined(__SSE2__)
#define OB_SIMD_SSE2 1
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC system_header
#endif
#include <emmintrin.h>
#endif

/* Strict-aliasing-safe unaligned 64-bit load (compiles to a single LDR/MOV). */
static inline uint64_t ob_load_u64_unaligned(const uint8_t *p) {
    uint64_t v = 0;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline uint32_t ob_load_u32_unaligned(const uint8_t *p) {
    uint32_t v = 0;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline uint16_t ob_load_u16_unaligned(const uint8_t *p) {
    uint16_t v = 0;
    memcpy(&v, p, sizeof(v));
    return v;
}

/* =========================================================================
 * Portable 64-bit SWAR Implementations
 * ========================================================================= */

static inline bool ob_is_ascii_swar(const uint8_t *p, size_t n) {
    size_t i = 0;
    while (i + 32u <= n) {
        uint64_t w0 = ob_load_u64_unaligned(p + i);
        uint64_t w1 = ob_load_u64_unaligned(p + i + 8u);
        uint64_t w2 = ob_load_u64_unaligned(p + i + 16u);
        uint64_t w3 = ob_load_u64_unaligned(p + i + 24u);
        if (((w0 | w1 | w2 | w3) & 0x8080808080808080ULL) != 0ULL) {
            return false;
        }
        i += 32u;
    }
    while (i + 8u <= n) {
        if ((ob_load_u64_unaligned(p + i) & 0x8080808080808080ULL) != 0ULL) {
            return false;
        }
        i += 8u;
    }
    if (i < n && n >= 8u) {
        return (ob_load_u64_unaligned(p + n - 8u) & 0x8080808080808080ULL) == 0ULL;
    }
    if (i + 4u <= n) {
        if ((ob_load_u32_unaligned(p + i) & 0x80808080u) != 0u) {
            return false;
        }
        if (n > 4u) {
            return (ob_load_u32_unaligned(p + n - 4u) & 0x80808080u) == 0u;
        }
        return true;
    }
    for (; i < n; i++) {
        if (p[i] >= 0x80u) {
            return false;
        }
    }
    return true;
}

static inline bool ob_all_valid_bools_swar(const uint8_t *p, size_t n) {
    size_t i = 0;
    while (i + 32u <= n) {
        uint64_t w0 = ob_load_u64_unaligned(p + i);
        uint64_t w1 = ob_load_u64_unaligned(p + i + 8u);
        uint64_t w2 = ob_load_u64_unaligned(p + i + 16u);
        uint64_t w3 = ob_load_u64_unaligned(p + i + 24u);
        if (((w0 | w1 | w2 | w3) & 0xFEFEFEFEFEFEFEFEULL) != 0ULL) {
            return false;
        }
        i += 32u;
    }
    while (i + 8u <= n) {
        if ((ob_load_u64_unaligned(p + i) & 0xFEFEFEFEFEFEFEFEULL) != 0ULL) {
            return false;
        }
        i += 8u;
    }
    if (i < n && n >= 8u) {
        return (ob_load_u64_unaligned(p + n - 8u) & 0xFEFEFEFEFEFEFEFEULL) == 0ULL;
    }
    if (i + 4u <= n) {
        if ((ob_load_u32_unaligned(p + i) & 0xFEFEFEFEu) != 0u) {
            return false;
        }
        if (n > 4u) {
            return (ob_load_u32_unaligned(p + n - 4u) & 0xFEFEFEFEu) == 0u;
        }
        return true;
    }
    for (; i < n; i++) {
        if (p[i] > 1u) {
            return false;
        }
    }
    return true;
}

static inline size_t ob_validate_1b_varints_swar(const uint8_t *p, size_t limit) {
    size_t i = 0;
    while (i + 8u <= limit) {
        if ((ob_load_u64_unaligned(p + i) & 0x0101010101010101ULL) != 0x0101010101010101ULL) {
            break;
        }
        i += 8u;
    }
    if (i + 4u <= limit && (ob_load_u32_unaligned(p + i) & 0x01010101u) == 0x01010101u) {
        i += 4u;
    }
    return i;
}

static inline size_t ob_decode_1b_varints_u32_swar(const uint8_t *src, uint32_t *dst,
                                                   size_t limit) {
    size_t i = 0;
    while (i + 8u <= limit) {
        uint64_t w = ob_load_u64_unaligned(src + i);
        if ((w & 0x0101010101010101ULL) != 0x0101010101010101ULL) {
            break;
        }
        dst[i + 0u] = (uint32_t)((w >> 1) & 0x7Fu);
        dst[i + 1u] = (uint32_t)((w >> 9) & 0x7Fu);
        dst[i + 2u] = (uint32_t)((w >> 17) & 0x7Fu);
        dst[i + 3u] = (uint32_t)((w >> 25) & 0x7Fu);
        dst[i + 4u] = (uint32_t)((w >> 33) & 0x7Fu);
        dst[i + 5u] = (uint32_t)((w >> 41) & 0x7Fu);
        dst[i + 6u] = (uint32_t)((w >> 49) & 0x7Fu);
        dst[i + 7u] = (uint32_t)((w >> 57) & 0x7Fu);
        i += 8u;
    }
    if (i + 4u <= limit) {
        uint32_t w = ob_load_u32_unaligned(src + i);
        if ((w & 0x01010101u) == 0x01010101u) {
            dst[i + 0u] = (w >> 1) & 0x7Fu;
            dst[i + 1u] = (w >> 9) & 0x7Fu;
            dst[i + 2u] = (w >> 17) & 0x7Fu;
            dst[i + 3u] = (w >> 25) & 0x7Fu;
            i += 4u;
        }
    }
    return i;
}

static inline size_t ob_decode_1b_varints_i32_swar(const uint8_t *src, int32_t *dst, size_t limit) {
    size_t i = 0;
    while (i + 8u <= limit) {
        uint64_t w = ob_load_u64_unaligned(src + i);
        if ((w & 0x0101010101010101ULL) != 0x0101010101010101ULL) {
            break;
        }
        for (size_t k = 0; k < 8u; k++) {
            uint32_t u = (uint32_t)((w >> (k * 8u + 1u)) & 0x7Fu);
            dst[i + k] = (int32_t)((u >> 1) ^ (0u - (u & 1u)));
        }
        i += 8u;
    }
    if (i + 4u <= limit) {
        uint32_t w = ob_load_u32_unaligned(src + i);
        if ((w & 0x01010101u) == 0x01010101u) {
            for (size_t k = 0; k < 4u; k++) {
                uint32_t u = (w >> (k * 8u + 1u)) & 0x7Fu;
                dst[i + k] = (int32_t)((u >> 1) ^ (0u - (u & 1u)));
            }
            i += 4u;
        }
    }
    return i;
}

static inline size_t ob_encode_1b_varints_u32_swar(const uint32_t *src, size_t count,
                                                   uint8_t *dst) {
    size_t i = 0;
    while (i + 4u <= count) {
        uint32_t a = src[i + 0u];
        uint32_t b = src[i + 1u];
        uint32_t c = src[i + 2u];
        uint32_t d = src[i + 3u];
        if (((a | b | c | d) & ~0x7Fu) != 0u) {
            break;
        }
        dst[i + 0u] = (uint8_t)((a << 1) | 1u);
        dst[i + 1u] = (uint8_t)((b << 1) | 1u);
        dst[i + 2u] = (uint8_t)((c << 1) | 1u);
        dst[i + 3u] = (uint8_t)((d << 1) | 1u);
        i += 4u;
    }
    return i;
}

/* =========================================================================
 * Architecture-Specific SIMD Dispatch (NEON / AVX2 / SSE2 / SWAR)
 * ========================================================================= */

#if defined(OB_SIMD_NEON)

static inline bool ob_is_ascii_simd(const uint8_t *p, size_t n) {
    if (n < 16u) {
        return ob_is_ascii_swar(p, n);
    }
    size_t i = 0;
    while (i + 256u <= n) {
        const uint8_t *q = p + i;
        uint8x16_t a0 = vorrq_u8(vorrq_u8(vld1q_u8(q), vld1q_u8(q + 16)),
                                 vorrq_u8(vld1q_u8(q + 32), vld1q_u8(q + 48)));
        uint8x16_t a1 = vorrq_u8(vorrq_u8(vld1q_u8(q + 64), vld1q_u8(q + 80)),
                                 vorrq_u8(vld1q_u8(q + 96), vld1q_u8(q + 112)));
        uint8x16_t a2 = vorrq_u8(vorrq_u8(vld1q_u8(q + 128), vld1q_u8(q + 144)),
                                 vorrq_u8(vld1q_u8(q + 160), vld1q_u8(q + 176)));
        uint8x16_t a3 = vorrq_u8(vorrq_u8(vld1q_u8(q + 192), vld1q_u8(q + 208)),
                                 vorrq_u8(vld1q_u8(q + 224), vld1q_u8(q + 240)));
        if (vmaxvq_u8(vorrq_u8(vorrq_u8(a0, a1), vorrq_u8(a2, a3))) >= 0x80u) {
            return false;
        }
        i += 256u;
    }
    uint8x16_t acc = vdupq_n_u8(0);
    while (i + 64u <= n) {
        const uint8_t *q = p + i;
        acc = vorrq_u8(acc, vorrq_u8(vorrq_u8(vld1q_u8(q), vld1q_u8(q + 16)),
                                     vorrq_u8(vld1q_u8(q + 32), vld1q_u8(q + 48))));
        i += 64u;
    }
    while (i + 16u <= n) {
        acc = vorrq_u8(acc, vld1q_u8(p + i));
        i += 16u;
    }
    if (i < n) {
        acc = vorrq_u8(acc, vld1q_u8(p + n - 16u));
    }
    return vmaxvq_u8(acc) < 0x80u;
}

static inline bool ob_all_valid_bools_simd(const uint8_t *p, size_t n) {
    if (n < 16u) {
        return ob_all_valid_bools_swar(p, n);
    }
    size_t i = 0;
    while (i + 256u <= n) {
        const uint8_t *q = p + i;
        uint8x16_t a0 = vorrq_u8(vorrq_u8(vld1q_u8(q), vld1q_u8(q + 16)),
                                 vorrq_u8(vld1q_u8(q + 32), vld1q_u8(q + 48)));
        uint8x16_t a1 = vorrq_u8(vorrq_u8(vld1q_u8(q + 64), vld1q_u8(q + 80)),
                                 vorrq_u8(vld1q_u8(q + 96), vld1q_u8(q + 112)));
        uint8x16_t a2 = vorrq_u8(vorrq_u8(vld1q_u8(q + 128), vld1q_u8(q + 144)),
                                 vorrq_u8(vld1q_u8(q + 160), vld1q_u8(q + 176)));
        uint8x16_t a3 = vorrq_u8(vorrq_u8(vld1q_u8(q + 192), vld1q_u8(q + 208)),
                                 vorrq_u8(vld1q_u8(q + 224), vld1q_u8(q + 240)));
        if (vmaxvq_u8(vorrq_u8(vorrq_u8(a0, a1), vorrq_u8(a2, a3))) > 1u) {
            return false;
        }
        i += 256u;
    }
    uint8x16_t acc = vdupq_n_u8(0);
    while (i + 64u <= n) {
        const uint8_t *q = p + i;
        acc = vorrq_u8(acc, vorrq_u8(vorrq_u8(vld1q_u8(q), vld1q_u8(q + 16)),
                                     vorrq_u8(vld1q_u8(q + 32), vld1q_u8(q + 48))));
        i += 64u;
    }
    while (i + 16u <= n) {
        acc = vorrq_u8(acc, vld1q_u8(p + i));
        i += 16u;
    }
    if (i < n) {
        acc = vorrq_u8(acc, vld1q_u8(p + n - 16u));
    }
    return vmaxvq_u8(acc) <= 1u;
}

static inline size_t ob_validate_1b_varints_simd(const uint8_t *p, size_t limit) {
    if (limit < 16u) {
        return ob_validate_1b_varints_swar(p, limit);
    }
    uint8x16_t v01 = vdupq_n_u8(1u);
    size_t i = 0;
    while (i + 64u <= limit) {
        const uint8_t *q = p + i;
        uint8x16_t a = vandq_u8(vandq_u8(vld1q_u8(q), vld1q_u8(q + 16)),
                                vandq_u8(vld1q_u8(q + 32), vld1q_u8(q + 48)));
        if (vminvq_u8(vandq_u8(a, v01)) == 0u) {
            break;
        }
        i += 64u;
    }
    while (i + 16u <= limit) {
        if (vminvq_u8(vandq_u8(vld1q_u8(p + i), v01)) == 0u) {
            break;
        }
        i += 16u;
    }
    return i + ob_validate_1b_varints_swar(p + i, limit - i);
}

static inline size_t ob_decode_1b_varints_u32_simd(const uint8_t *src, uint32_t *dst,
                                                   size_t limit) {
    if (limit < 16u) {
        return ob_decode_1b_varints_u32_swar(src, dst, limit);
    }
    uint8x16_t v01 = vdupq_n_u8(1u);
    size_t i = 0;
    while (i + 16u <= limit) {
        uint8x16_t v = vld1q_u8(src + i);
        if (vminvq_u8(vandq_u8(v, v01)) == 0u) {
            break;
        }
        uint8x16_t u = vshrq_n_u8(v, 1);
        uint16x8_t lo16 = vmovl_u8(vget_low_u8(u));
        uint16x8_t hi16 = vmovl_u8(vget_high_u8(u));
        vst1q_u32(dst + i, vmovl_u16(vget_low_u16(lo16)));
        vst1q_u32(dst + i + 4, vmovl_u16(vget_high_u16(lo16)));
        vst1q_u32(dst + i + 8, vmovl_u16(vget_low_u16(hi16)));
        vst1q_u32(dst + i + 12, vmovl_u16(vget_high_u16(hi16)));
        i += 16u;
    }
    return i + ob_decode_1b_varints_u32_swar(src + i, dst + i, limit - i);
}

static inline size_t ob_decode_1b_varints_i32_simd(const uint8_t *src, int32_t *dst, size_t limit) {
    if (limit < 16u) {
        return ob_decode_1b_varints_i32_swar(src, dst, limit);
    }
    uint8x16_t v01 = vdupq_n_u8(1u);
    size_t i = 0;
    while (i + 16u <= limit) {
        uint8x16_t v = vld1q_u8(src + i);
        if (vminvq_u8(vandq_u8(v, v01)) == 0u) {
            break;
        }
        uint8x16_t u = vshrq_n_u8(v, 1);
        int8x16_t mask = vnegq_s8(vreinterpretq_s8_u8(vandq_u8(u, v01)));
        int8x16_t s8 = veorq_s8(vreinterpretq_s8_u8(vshrq_n_u8(u, 1)), mask);
        int16x8_t lo16 = vmovl_s8(vget_low_s8(s8));
        int16x8_t hi16 = vmovl_s8(vget_high_s8(s8));
        vst1q_s32(dst + i, vmovl_s16(vget_low_s16(lo16)));
        vst1q_s32(dst + i + 4, vmovl_s16(vget_high_s16(lo16)));
        vst1q_s32(dst + i + 8, vmovl_s16(vget_low_s16(hi16)));
        vst1q_s32(dst + i + 12, vmovl_s16(vget_high_s16(hi16)));
        i += 16u;
    }
    return i + ob_decode_1b_varints_i32_swar(src + i, dst + i, limit - i);
}

static inline size_t ob_encode_1b_varints_u32_simd(const uint32_t *src, size_t count,
                                                   uint8_t *dst) {
    if (count < 16u) {
        return ob_encode_1b_varints_u32_swar(src, count, dst);
    }
    uint8x16_t v01 = vdupq_n_u8(1u);
    size_t i = 0;
    while (i + 16u <= count) {
        uint32x4_t v0 = vld1q_u32(src + i);
        uint32x4_t v1 = vld1q_u32(src + i + 4);
        uint32x4_t v2 = vld1q_u32(src + i + 8);
        uint32x4_t v3 = vld1q_u32(src + i + 12);
        uint32x4_t ored = vorrq_u32(vorrq_u32(v0, v1), vorrq_u32(v2, v3));
        if (vmaxvq_u32(ored) > 127u) {
            break;
        }
        uint16x8_t lo16 = vcombine_u16(vmovn_u32(v0), vmovn_u32(v1));
        uint16x8_t hi16 = vcombine_u16(vmovn_u32(v2), vmovn_u32(v3));
        uint8x16_t packed = vcombine_u8(vmovn_u16(lo16), vmovn_u16(hi16));
        vst1q_u8(dst + i, vorrq_u8(vshlq_n_u8(packed, 1), v01));
        i += 16u;
    }
    return i + ob_encode_1b_varints_u32_swar(src + i, count - i, dst + i);
}

#elif defined(OB_SIMD_AVX2)

static inline bool ob_is_ascii_simd(const uint8_t *p, size_t n) {
    if (n < 32u) {
        return ob_is_ascii_swar(p, n);
    }
    size_t i = 0;
    while (i + 128u <= n) {
        const uint8_t *q = p + i;
        __m256i v0 = _mm256_loadu_si256((const __m256i *)(const void *)q);
        __m256i v1 = _mm256_loadu_si256((const __m256i *)(const void *)(q + 32));
        __m256i v2 = _mm256_loadu_si256((const __m256i *)(const void *)(q + 64));
        __m256i v3 = _mm256_loadu_si256((const __m256i *)(const void *)(q + 96));
        if (_mm256_movemask_epi8(
                _mm256_or_si256(_mm256_or_si256(v0, v1), _mm256_or_si256(v2, v3))) != 0) {
            return false;
        }
        i += 128u;
    }
    __m256i acc = _mm256_setzero_si256();
    while (i + 32u <= n) {
        acc = _mm256_or_si256(acc, _mm256_loadu_si256((const __m256i *)(const void *)(p + i)));
        i += 32u;
    }
    if (i < n) {
        acc =
            _mm256_or_si256(acc, _mm256_loadu_si256((const __m256i *)(const void *)(p + n - 32u)));
    }
    return _mm256_movemask_epi8(acc) == 0;
}

static inline bool ob_all_valid_bools_simd(const uint8_t *p, size_t n) {
    if (n < 32u) {
        return ob_all_valid_bools_swar(p, n);
    }
    __m256i mask_fe = _mm256_set1_epi8((char)0xFEu);
    size_t i = 0;
    __m256i acc = _mm256_setzero_si256();
    while (i + 32u <= n) {
        acc = _mm256_or_si256(acc, _mm256_loadu_si256((const __m256i *)(const void *)(p + i)));
        i += 32u;
    }
    if (i < n) {
        acc =
            _mm256_or_si256(acc, _mm256_loadu_si256((const __m256i *)(const void *)(p + n - 32u)));
    }
    return _mm256_testz_si256(acc, mask_fe) != 0;
}

static inline size_t ob_validate_1b_varints_simd(const uint8_t *p, size_t limit) {
    if (limit < 32u) {
        return ob_validate_1b_varints_swar(p, limit);
    }
    size_t i = 0;
    while (i + 32u <= limit) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(const void *)(p + i));
        if (_mm256_movemask_epi8(_mm256_slli_epi16(v, 7)) != -1) {
            break;
        }
        i += 32u;
    }
    return i + ob_validate_1b_varints_swar(p + i, limit - i);
}

static inline size_t ob_decode_1b_varints_u32_simd(const uint8_t *src, uint32_t *dst,
                                                   size_t limit) {
    if (limit < 32u) {
        return ob_decode_1b_varints_u32_swar(src, dst, limit);
    }
    __m256i v7f = _mm256_set1_epi8(0x7F);
    size_t i = 0;
    while (i + 32u <= limit) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(const void *)(src + i));
        if (_mm256_movemask_epi8(_mm256_slli_epi16(v, 7)) != -1) {
            break;
        }
        __m256i u = _mm256_and_si256(_mm256_srli_epi16(v, 1), v7f);
        __m128i lo = _mm256_castsi256_si128(u);
        __m128i hi = _mm256_extracti128_si256(u, 1);
        _mm256_storeu_si256((__m256i *)(void *)(dst + i), _mm256_cvtepu8_epi32(lo));
        _mm256_storeu_si256((__m256i *)(void *)(dst + i + 8),
                            _mm256_cvtepu8_epi32(_mm_srli_si128(lo, 8)));
        _mm256_storeu_si256((__m256i *)(void *)(dst + i + 16), _mm256_cvtepu8_epi32(hi));
        _mm256_storeu_si256((__m256i *)(void *)(dst + i + 24),
                            _mm256_cvtepu8_epi32(_mm_srli_si128(hi, 8)));
        i += 32u;
    }
    return i + ob_decode_1b_varints_u32_swar(src + i, dst + i, limit - i);
}

static inline size_t ob_decode_1b_varints_i32_simd(const uint8_t *src, int32_t *dst, size_t limit) {
    if (limit < 32u) {
        return ob_decode_1b_varints_i32_swar(src, dst, limit);
    }
    __m256i v7f = _mm256_set1_epi8(0x7F);
    __m256i v3f = _mm256_set1_epi8(0x3F);
    __m256i v01 = _mm256_set1_epi8(0x01);
    __m256i zero = _mm256_setzero_si256();
    size_t i = 0;
    while (i + 32u <= limit) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(const void *)(src + i));
        if (_mm256_movemask_epi8(_mm256_slli_epi16(v, 7)) != -1) {
            break;
        }
        __m256i u = _mm256_and_si256(_mm256_srli_epi16(v, 1), v7f);
        __m256i mask = _mm256_sub_epi8(zero, _mm256_and_si256(u, v01));
        __m256i s8 = _mm256_xor_si256(_mm256_and_si256(_mm256_srli_epi16(u, 1), v3f), mask);
        __m128i lo = _mm256_castsi256_si128(s8);
        __m128i hi = _mm256_extracti128_si256(s8, 1);
        _mm256_storeu_si256((__m256i *)(void *)(dst + i), _mm256_cvtepi8_epi32(lo));
        _mm256_storeu_si256((__m256i *)(void *)(dst + i + 8),
                            _mm256_cvtepi8_epi32(_mm_srli_si128(lo, 8)));
        _mm256_storeu_si256((__m256i *)(void *)(dst + i + 16), _mm256_cvtepi8_epi32(hi));
        _mm256_storeu_si256((__m256i *)(void *)(dst + i + 24),
                            _mm256_cvtepi8_epi32(_mm_srli_si128(hi, 8)));
        i += 32u;
    }
    return i + ob_decode_1b_varints_i32_swar(src + i, dst + i, limit - i);
}

static inline size_t ob_encode_1b_varints_u32_simd(const uint32_t *src, size_t count,
                                                   uint8_t *dst) {
    return ob_encode_1b_varints_u32_swar(src, count, dst);
}

#elif defined(OB_SIMD_SSE2)

static inline bool ob_is_ascii_simd(const uint8_t *p, size_t n) {
    if (n < 16u) {
        return ob_is_ascii_swar(p, n);
    }
    size_t i = 0;
    __m128i acc = _mm_setzero_si128();
    while (i + 64u <= n) {
        const uint8_t *q = p + i;
        __m128i v0 = _mm_loadu_si128((const __m128i *)(const void *)q);
        __m128i v1 = _mm_loadu_si128((const __m128i *)(const void *)(q + 16));
        __m128i v2 = _mm_loadu_si128((const __m128i *)(const void *)(q + 32));
        __m128i v3 = _mm_loadu_si128((const __m128i *)(const void *)(q + 48));
        acc = _mm_or_si128(acc, _mm_or_si128(_mm_or_si128(v0, v1), _mm_or_si128(v2, v3)));
        i += 64u;
    }
    while (i + 16u <= n) {
        acc = _mm_or_si128(acc, _mm_loadu_si128((const __m128i *)(const void *)(p + i)));
        i += 16u;
    }
    if (i < n) {
        acc = _mm_or_si128(acc, _mm_loadu_si128((const __m128i *)(const void *)(p + n - 16u)));
    }
    return _mm_movemask_epi8(acc) == 0;
}

static inline bool ob_all_valid_bools_simd(const uint8_t *p, size_t n) {
    if (n < 16u) {
        return ob_all_valid_bools_swar(p, n);
    }
    __m128i mask_fe = _mm_set1_epi8((char)0xFEu);
    __m128i zero = _mm_setzero_si128();
    __m128i acc = _mm_setzero_si128();
    size_t i = 0;
    while (i + 16u <= n) {
        acc = _mm_or_si128(acc, _mm_loadu_si128((const __m128i *)(const void *)(p + i)));
        i += 16u;
    }
    if (i < n) {
        acc = _mm_or_si128(acc, _mm_loadu_si128((const __m128i *)(const void *)(p + n - 16u)));
    }
    return _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_and_si128(acc, mask_fe), zero)) == 0xFFFF;
}

static inline size_t ob_validate_1b_varints_simd(const uint8_t *p, size_t limit) {
    if (limit < 16u) {
        return ob_validate_1b_varints_swar(p, limit);
    }
    size_t i = 0;
    while (i + 16u <= limit) {
        __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(p + i));
        if (_mm_movemask_epi8(_mm_slli_epi16(v, 7)) != 0xFFFF) {
            break;
        }
        i += 16u;
    }
    return i + ob_validate_1b_varints_swar(p + i, limit - i);
}

static inline size_t ob_decode_1b_varints_u32_simd(const uint8_t *src, uint32_t *dst,
                                                   size_t limit) {
    return ob_decode_1b_varints_u32_swar(src, dst, limit);
}

static inline size_t ob_decode_1b_varints_i32_simd(const uint8_t *src, int32_t *dst, size_t limit) {
    return ob_decode_1b_varints_i32_swar(src, dst, limit);
}

static inline size_t ob_encode_1b_varints_u32_simd(const uint32_t *src, size_t count,
                                                   uint8_t *dst) {
    return ob_encode_1b_varints_u32_swar(src, count, dst);
}

#else

static inline bool ob_is_ascii_simd(const uint8_t *p, size_t n) {
    return ob_is_ascii_swar(p, n);
}

static inline bool ob_all_valid_bools_simd(const uint8_t *p, size_t n) {
    return ob_all_valid_bools_swar(p, n);
}

static inline size_t ob_validate_1b_varints_simd(const uint8_t *p, size_t limit) {
    return ob_validate_1b_varints_swar(p, limit);
}

static inline size_t ob_decode_1b_varints_u32_simd(const uint8_t *src, uint32_t *dst,
                                                   size_t limit) {
    return ob_decode_1b_varints_u32_swar(src, dst, limit);
}

static inline size_t ob_decode_1b_varints_i32_simd(const uint8_t *src, int32_t *dst, size_t limit) {
    return ob_decode_1b_varints_i32_swar(src, dst, limit);
}

static inline size_t ob_encode_1b_varints_u32_simd(const uint32_t *src, size_t count,
                                                   uint8_t *dst) {
    return ob_encode_1b_varints_u32_swar(src, count, dst);
}

#endif

#endif /* OMNIBUF_GM_SIMD_H */
