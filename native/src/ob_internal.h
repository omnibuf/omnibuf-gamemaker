#ifndef OMNIBUF_GM_INTERNAL_H
#define OMNIBUF_GM_INTERNAL_H

#include "omnibuf_gm.h"
#include "ob_simd.h"

#if defined(__GNUC__) || defined(__clang__)
#define OB_LIKELY(x) __builtin_expect(!!(x), 1)
#define OB_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define OB_LIKELY(x) (x)
#define OB_UNLIKELY(x) (x)
#endif

static inline bool ob_charge_elements(ob_decode_state_t *st, size_t n) {
    if (n > st->max_total_elements || st->total_elements > st->max_total_elements - n) {
        return false;
    }
    st->total_elements += n;
    return true;
}

static inline int ob_bytes_cmp(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen) {
    size_t min_len = alen < blen ? alen : blen;
    for (size_t i = 0; i < min_len; i++) {
        if (a[i] != b[i]) {
            return (a[i] < b[i]) ? -1 : 1;
        }
    }
    if (alen == blen) {
        return 0;
    }
    return (alen < blen) ? -1 : 1;
}

/* =========================================================================
 * Inline Hot-Path Varint, Little-Endian, and Fast Writer Helpers
 * ========================================================================= */

static inline size_t ob_varint_size_inline(uint64_t v) {
    if (v <= 127u) {
        return 1u;
    }
    if (v <= 16383u) {
        return 2u;
    }
    if (v <= 536870911u) {
        return 4u;
    }
    return 9u;
}

static inline uint8_t *ob_put_varint_fast(uint8_t *p, uint64_t v) {
    if (OB_LIKELY(v <= 127u)) {
        *p = (uint8_t)((v << 1) | 1u);
        return p + 1u;
    }
    if (v <= 16383u) {
        uint16_t u = (uint16_t)((v << 2) | 2u);
        p[0] = (uint8_t)(u & 0xFFu);
        p[1] = (uint8_t)(u >> 8);
        return p + 2u;
    }
    if (v <= 536870911u) {
        uint32_t u = (uint32_t)((v << 3) | 4u);
        memcpy(p, &u, 4u);
        return p + 4u;
    }
    p[0] = 0x00u;
    memcpy(p + 1u, &v, 8u);
    return p + 9u;
}

static inline uint8_t *ob_put_u32_fast(uint8_t *p, uint32_t v) {
    memcpy(p, &v, 4u);
    return p + 4u;
}

static inline uint8_t *ob_put_u64_fast(uint8_t *p, uint64_t v) {
    memcpy(p, &v, 8u);
    return p + 8u;
}

static inline uint8_t *ob_put_f32_fast(uint8_t *p, float v) {
    memcpy(p, &v, 4u);
    return p + 4u;
}

static inline uint8_t *ob_put_f64_fast(uint8_t *p, double v) {
    memcpy(p, &v, 8u);
    return p + 8u;
}

static inline uint64_t ob_zigzag_encode_inline(int64_t n) {
    uint64_t u = (uint64_t)n;
    uint64_t mask = (n < 0) ? UINT64_MAX : 0u;
    return (u << 1) ^ mask;
}

static inline int64_t ob_zigzag_decode_inline(uint64_t u) {
    if ((u & 1u) != 0u) {
        return -(int64_t)(u >> 1) - 1;
    }
    return (int64_t)(u >> 1);
}

/* Inline TZCNT prefix-varint decode. Returns bytes consumed (0 on error). */
static inline size_t ob_varint_decode_fast(const uint8_t *buf, size_t len, uint64_t *out) {
    if (OB_UNLIKELY(len == 0)) {
        return 0;
    }
    uint8_t b0 = buf[0];
    if (OB_LIKELY((b0 & 1u) != 0u)) {
        *out = (uint64_t)(b0 >> 1);
        return 1u;
    }
    if ((b0 & 2u) != 0u) {
        if (OB_UNLIKELY(len < 2u)) {
            return 0;
        }
        uint16_t u = ob_load_u16_unaligned(buf);
        *out = (uint64_t)(u >> 2);
        return 2u;
    }
    if ((b0 & 4u) != 0u) {
        if (OB_UNLIKELY(len < 4u)) {
            return 0;
        }
        uint32_t u = ob_load_u32_unaligned(buf);
        *out = (uint64_t)(u >> 3);
        return 4u;
    }
    if (b0 == 0x00u) {
        if (OB_UNLIKELY(len < 9u)) {
            return 0;
        }
        *out = ob_load_u64_unaligned(buf + 1u);
        return 9u;
    }
    return 0;
}

/* O(1) inline header-hop skip (no indirect jump table, no inner element scanning). */
static inline bool ob_hop_value_inline(const uint8_t *buf, size_t len, size_t pos, uint8_t wt,
                                       size_t *next_pos) {
    if (wt >= OB_WIRE_STRING) {
        if (OB_UNLIKELY(pos >= len)) {
            return false;
        }
        uint8_t b0 = buf[pos];
        size_t blen = 0;
        size_t vn = 0;
        if (OB_LIKELY((b0 & 1u) != 0u)) {
            blen = (size_t)(b0 >> 1);
            vn = 1u;
        } else if ((b0 & 2u) != 0u && len - pos >= 2u) {
            blen = (size_t)(ob_load_u16_unaligned(buf + pos) >> 2);
            vn = 2u;
        } else {
            uint64_t blen64 = 0;
            vn = ob_varint_decode_fast(buf + pos, len - pos, &blen64);
            if (OB_UNLIKELY(vn == 0 || blen64 > (uint64_t)(len - pos - vn))) {
                return false;
            }
            blen = (size_t)blen64;
        }
        if (OB_UNLIKELY(blen > len - pos - vn || (wt == OB_WIRE_EXTENDED && blen < 1u))) {
            return false;
        }
        *next_pos = pos + vn + blen;
        return true;
    }
    if (wt <= OB_WIRE_SINT) {
        if (OB_UNLIKELY(pos >= len)) {
            return false;
        }
        uint8_t b0 = buf[pos];
        size_t step = ((b0 & 1u) != 0u)   ? 1u
                      : ((b0 & 2u) != 0u) ? 2u
                      : ((b0 & 4u) != 0u) ? 4u
                      : (b0 == 0x00u)     ? 9u
                                          : 0u;
        if (OB_UNLIKELY(step == 0u || len - pos < step)) {
            return false;
        }
        *next_pos = pos + step;
        return true;
    }
    if (wt <= OB_WIRE_BOOL_TRUE) {
        *next_pos = pos;
        return true;
    }
    /* WireFixed32/Sfixed32/Float32 (4,6,8 -> even) = 4B; Fixed64/Sfixed64/Float64 (5,7,9 -> odd) = 8B */
    size_t width = ((wt & 1u) == 0u) ? 4u : 8u;
    if (OB_UNLIKELY(len - pos < width)) {
        return false;
    }
    *next_pos = pos + width;
    return true;
}

static inline bool ob_buf_ensure_fast(ob_buf_t *b, size_t additional) {
    if (OB_LIKELY(!b->oom && additional <= b->cap - b->len)) {
        return true;
    }
    return ob_buf_reserve(b, additional);
}

static inline void *ob_arena_alloc_fast(ob_arena_t *a, size_t size, size_t align) {
    size_t mask = align - 1u;
    size_t aligned = (a->pos + mask) & ~mask;
    if (OB_LIKELY(aligned <= a->cap && size <= a->cap - aligned)) {
        void *ptr = a->buf + aligned;
        a->pos = aligned + size;
        return ptr;
    }
    return ob_arena_alloc(a, size, align);
}

/* Internal Field #0 helpers shared between wire/blind/struct */
ob_status_t ob_read_len_slice(const uint8_t *buf, size_t len, size_t pos, uint64_t min_len,
                              const uint8_t **slice_ptr, size_t *slice_len, size_t *next_pos);
ob_status_t ob_read_str_slice(const uint8_t *buf, size_t len, size_t pos, const uint8_t **slice_ptr,
                              size_t *slice_len, size_t *next_pos);

#endif /* OMNIBUF_GM_INTERNAL_H */
