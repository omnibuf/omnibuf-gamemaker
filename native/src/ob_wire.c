#include "ob_internal.h"

#include <stdlib.h>
#include <string.h>

const char *ob_status_string(ob_status_t status) {
    switch (status) {
    case OB_OK:
        return "ok";
    case OB_ERR_TRUNCATED:
        return "omnibuf: truncated input";
    case OB_ERR_RESERVED_VARINT:
        return "omnibuf: reserved varint prefix";
    case OB_ERR_INVALID_TAG:
        return "omnibuf: invalid field tag";
    case OB_ERR_INVALID_UTF8:
        return "omnibuf: invalid UTF-8 string";
    case OB_ERR_INVALID_BOOL:
        return "omnibuf: invalid boolean byte in container";
    case OB_ERR_INVALID_CONTAINER:
        return "omnibuf: invalid container header";
    case OB_ERR_DEPTH_EXCEEDED:
        return "omnibuf: nesting depth exceeds MaxNestingDepth";
    case OB_ERR_TRAILING_BYTES:
        return "omnibuf: trailing bytes in container";
    case OB_ERR_FIELD0_INVALID:
        return "omnibuf: invalid Field #0 SchemaMeta";
    case OB_ERR_WIRE_EXTENDED:
        return "omnibuf: invalid or unrecognized WireExtended payload";
    case OB_ERR_SHAPE_MISMATCH:
        return "omnibuf: field wire shape mismatch";
    case OB_ERR_NAME_COLLISION:
        return "omnibuf: Field #0 name collision";
    case OB_ERR_NON_FINITE_FLOAT:
        return "omnibuf: non-finite IEEE-754 float cannot be encoded as JSON";
    case OB_ERR_LIMIT_EXCEEDED:
        return "omnibuf: message or element limit exceeded";
    case OB_ERR_JSON_SYNTAX:
        return "omnibuf: invalid JSON syntax";
    case OB_ERR_BUFFER_TOO_SMALL:
        return "omnibuf: output buffer too small";
    case OB_ERR_OUT_OF_MEMORY:
        return "omnibuf: out of memory";
    case OB_ERR_INVALID_ARG:
        return "omnibuf: invalid argument";
    default:
        return "omnibuf: unknown error";
    }
}

/* =========================================================================
 * Growable Byte Buffer
 * ========================================================================= */

void ob_buf_init(ob_buf_t *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = false;
}

void ob_buf_free(ob_buf_t *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = false;
}

void ob_buf_reset(ob_buf_t *b) {
    b->len = 0;
    b->oom = false;
}

/* =========================================================================
 * Stack-Backed Bump Arena (zero-malloc hot path with heap overflow)
 * ========================================================================= */

void ob_arena_init(ob_arena_t *a, uint8_t *backing, size_t backing_cap) {
    a->buf = backing;
    a->pos = 0;
    a->cap = backing_cap;
    a->overflow = NULL;
    a->overflow_len = 0;
    a->overflow_cap = 0;
    a->overflow_bytes = 0;
}

void ob_arena_reset(ob_arena_t *a) {
    a->pos = 0;
    for (size_t i = 0; i < a->overflow_len; i++) {
        free(a->overflow[i]);
    }
    a->overflow_len = 0;
    a->overflow_bytes = 0;
}

void ob_arena_free(ob_arena_t *a) {
    ob_arena_reset(a);
    free(a->overflow);
    a->overflow = NULL;
    a->overflow_cap = 0;
}

void *ob_arena_alloc(ob_arena_t *a, size_t size, size_t align) {
    if (size == 0) {
        return NULL;
    }
    size_t mask = (align > 1u) ? (align - 1u) : 0u;
    size_t aligned = (a->pos + mask) & ~mask;
    if (OB_LIKELY(aligned <= a->cap && size <= a->cap - aligned)) {
        void *ptr = a->buf + aligned;
        a->pos = aligned + size;
        return ptr;
    }
    if (size > OB_ARENA_MAX_OVERFLOW_BYTES ||
        a->overflow_bytes > OB_ARENA_MAX_OVERFLOW_BYTES - size) {
        return NULL;
    }
    void *mem = malloc(size);
    if (mem == NULL) {
        return NULL;
    }
    if (a->overflow_len == a->overflow_cap) {
        size_t ncap = a->overflow_cap == 0 ? 4u : a->overflow_cap * 2u;
        void **next = (void **)realloc(a->overflow, ncap * sizeof(void *));
        if (next == NULL) {
            free(mem);
            return NULL;
        }
        a->overflow = next;
        a->overflow_cap = ncap;
    }
    a->overflow[a->overflow_len++] = mem;
    a->overflow_bytes += size;
    return mem;
}

bool ob_buf_reserve(ob_buf_t *b, size_t additional) {
    if (b->oom) {
        return false;
    }
    if (additional > SIZE_MAX - b->len) {
        b->oom = true;
        return false;
    }
    size_t needed = b->len + additional;
    if (needed <= b->cap) {
        return true;
    }
    size_t new_cap = b->cap == 0 ? 256u : b->cap;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = needed;
            break;
        }
        new_cap *= 2u;
    }
    uint8_t *next = (uint8_t *)realloc(b->data, new_cap);
    if (next == NULL) {
        b->oom = true;
        return false;
    }
    b->data = next;
    b->cap = new_cap;
    return true;
}

bool ob_buf_push(ob_buf_t *b, uint8_t byte) {
    if (!ob_buf_reserve(b, 1u)) {
        return false;
    }
    b->data[b->len++] = byte;
    return true;
}

bool ob_buf_append(ob_buf_t *b, const void *src, size_t len) {
    if (len == 0) {
        return !b->oom;
    }
    if (!ob_buf_reserve(b, len)) {
        return false;
    }
    memcpy(b->data + b->len, src, len);
    b->len += len;
    return true;
}

bool ob_buf_append_str(ob_buf_t *b, const char *s) {
    return ob_buf_append(b, s, strlen(s));
}

bool ob_buf_append_varint(ob_buf_t *b, uint64_t v) {
    uint8_t tmp[9];
    size_t n = ob_varint_encode(v, tmp);
    return ob_buf_append(b, tmp, n);
}

bool ob_buf_append_tag(ob_buf_t *b, uint32_t field_num, uint8_t wire_type) {
    uint64_t tag = ((uint64_t)field_num << 4) | (uint64_t)(wire_type & 0x0Fu);
    return ob_buf_append_varint(b, tag);
}

bool ob_buf_append_u32_le(ob_buf_t *b, uint32_t v) {
    uint8_t tmp[4];
    tmp[0] = (uint8_t)(v & 0xFFu);
    tmp[1] = (uint8_t)((v >> 8) & 0xFFu);
    tmp[2] = (uint8_t)((v >> 16) & 0xFFu);
    tmp[3] = (uint8_t)((v >> 24) & 0xFFu);
    return ob_buf_append(b, tmp, 4u);
}

bool ob_buf_append_u64_le(ob_buf_t *b, uint64_t v) {
    uint8_t tmp[8];
    tmp[0] = (uint8_t)(v & 0xFFu);
    tmp[1] = (uint8_t)((v >> 8) & 0xFFu);
    tmp[2] = (uint8_t)((v >> 16) & 0xFFu);
    tmp[3] = (uint8_t)((v >> 24) & 0xFFu);
    tmp[4] = (uint8_t)((v >> 32) & 0xFFu);
    tmp[5] = (uint8_t)((v >> 40) & 0xFFu);
    tmp[6] = (uint8_t)((v >> 48) & 0xFFu);
    tmp[7] = (uint8_t)((v >> 56) & 0xFFu);
    return ob_buf_append(b, tmp, 8u);
}

bool ob_buf_append_f32_le(ob_buf_t *b, float v) {
    return ob_buf_append_u32_le(b, ob_f32_to_bits(v));
}

bool ob_buf_append_f64_le(ob_buf_t *b, double v) {
    return ob_buf_append_u64_le(b, ob_f64_to_bits(v));
}

bool ob_buf_append_string_payload(ob_buf_t *b, const char *s, size_t len) {
    if (!ob_buf_append_varint(b, (uint64_t)len)) {
        return false;
    }
    return ob_buf_append(b, s, len);
}

bool ob_buf_append_bytes_payload(ob_buf_t *b, const uint8_t *p, size_t len) {
    if (!ob_buf_append_varint(b, (uint64_t)len)) {
        return false;
    }
    return ob_buf_append(b, p, len);
}

size_t ob_buf_begin_container(ob_buf_t *b) {
    size_t pos = b->len;
    uint8_t placeholder[2] = {0, 0};
    (void)ob_buf_append(b, placeholder, 2u);
    return pos;
}

bool ob_buf_end_container(ob_buf_t *b, size_t len_pos) {
    if (b->oom || len_pos + 2u > b->len) {
        return false;
    }
    size_t body_len = b->len - (len_pos + 2u);
    if (body_len <= 16383u) {
        /* 2-byte prefix-varint fits in-place with zero memmove! */
        uint16_t u = (uint16_t)(((uint32_t)body_len << 2) | 2u);
        b->data[len_pos] = (uint8_t)(u & 0xFFu);
        b->data[len_pos + 1u] = (uint8_t)((u >> 8) & 0xFFu);
        return true;
    }
    uint8_t hdr[9];
    size_t hdr_len = ob_varint_encode((uint64_t)body_len, hdr);
    size_t shift = hdr_len - 2u;
    if (!ob_buf_reserve(b, shift)) {
        return false;
    }
    memmove(b->data + len_pos + hdr_len, b->data + len_pos + 2u, body_len);
    memcpy(b->data + len_pos, hdr, hdr_len);
    b->len += shift;
    return true;
}

/* =========================================================================
 * Wire Primitives
 * ========================================================================= */

size_t ob_varint_size(uint64_t v) {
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

size_t ob_varint_encode(uint64_t v, uint8_t out[9]) {
    if (v <= 127u) {
        out[0] = (uint8_t)((v << 1) | 1u);
        return 1u;
    }
    if (v <= 16383u) {
        uint16_t u = (uint16_t)((v << 2) | 2u);
        out[0] = (uint8_t)(u & 0xFFu);
        out[1] = (uint8_t)((u >> 8) & 0xFFu);
        return 2u;
    }
    if (v <= 536870911u) {
        uint32_t u = (uint32_t)((v << 3) | 4u);
        out[0] = (uint8_t)(u & 0xFFu);
        out[1] = (uint8_t)((u >> 8) & 0xFFu);
        out[2] = (uint8_t)((u >> 16) & 0xFFu);
        out[3] = (uint8_t)((u >> 24) & 0xFFu);
        return 4u;
    }
    out[0] = 0x00u;
    out[1] = (uint8_t)(v & 0xFFu);
    out[2] = (uint8_t)((v >> 8) & 0xFFu);
    out[3] = (uint8_t)((v >> 16) & 0xFFu);
    out[4] = (uint8_t)((v >> 24) & 0xFFu);
    out[5] = (uint8_t)((v >> 32) & 0xFFu);
    out[6] = (uint8_t)((v >> 40) & 0xFFu);
    out[7] = (uint8_t)((v >> 48) & 0xFFu);
    out[8] = (uint8_t)((v >> 56) & 0xFFu);
    return 9u;
}

size_t ob_varint_decode(const uint8_t *buf, size_t len, uint64_t *out, ob_status_t *err) {
    if (len == 0) {
        if (err != NULL) {
            *err = OB_ERR_TRUNCATED;
        }
        return 0;
    }
    uint8_t b0 = buf[0];
    if ((b0 & 1u) != 0u) {
        *out = (uint64_t)(b0 >> 1);
        if (err != NULL) {
            *err = OB_OK;
        }
        return 1u;
    }
    if ((b0 & 2u) != 0u) {
        if (len < 2u) {
            if (err != NULL) {
                *err = OB_ERR_TRUNCATED;
            }
            return 0;
        }
        uint16_t u = (uint16_t)((uint16_t)b0 | ((uint16_t)buf[1] << 8));
        *out = (uint64_t)(u >> 2);
        if (err != NULL) {
            *err = OB_OK;
        }
        return 2u;
    }
    if ((b0 & 4u) != 0u) {
        if (len < 4u) {
            if (err != NULL) {
                *err = OB_ERR_TRUNCATED;
            }
            return 0;
        }
        uint32_t u = (uint32_t)b0 | ((uint32_t)buf[1] << 8) | ((uint32_t)buf[2] << 16) |
                     ((uint32_t)buf[3] << 24);
        *out = (uint64_t)(u >> 3);
        if (err != NULL) {
            *err = OB_OK;
        }
        return 4u;
    }
    if (b0 == 0x00u) {
        if (len < 9u) {
            if (err != NULL) {
                *err = OB_ERR_TRUNCATED;
            }
            return 0;
        }
        *out = ob_read_u64_le(buf + 1);
        if (err != NULL) {
            *err = OB_OK;
        }
        return 9u;
    }
    if (err != NULL) {
        *err = OB_ERR_RESERVED_VARINT;
    }
    return 0;
}

uint64_t ob_zigzag_encode(int64_t n) {
    uint64_t u = (uint64_t)n;
    uint64_t mask = (n < 0) ? UINT64_MAX : 0u;
    return (u << 1) ^ mask;
}

int64_t ob_zigzag_decode(uint64_t u) {
    if ((u & 1u) != 0u) {
        return -(int64_t)(u >> 1) - 1;
    }
    return (int64_t)(u >> 1);
}

uint32_t ob_read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint64_t ob_read_u64_le(const uint8_t *p) {
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) |
           ((uint64_t)p[3] << 24) | ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

uint32_t ob_f32_to_bits(float f) {
    uint32_t bits = 0;
    memcpy(&bits, &f, sizeof(bits));
    return bits;
}

float ob_bits_to_f32(uint32_t bits) {
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

uint64_t ob_f64_to_bits(double d) {
    uint64_t bits = 0;
    memcpy(&bits, &d, sizeof(bits));
    return bits;
}

double ob_bits_to_f64(uint64_t bits) {
    double d = 0.0;
    memcpy(&d, &bits, sizeof(d));
    return d;
}

bool ob_valid_utf8(const uint8_t *buf, size_t len) {
    if (OB_LIKELY(ob_is_ascii_simd(buf, len))) {
        return true;
    }
    size_t i = 0;
    while (i < len) {
        uint8_t c = buf[i];
        if (c < 0x80u) {
            i += 1u;
        } else if ((c & 0xE0u) == 0xC0u) {
            if (c < 0xC2u || i + 1u >= len) {
                return false;
            }
            if ((buf[i + 1u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 2u;
        } else if ((c & 0xF0u) == 0xE0u) {
            if (i + 2u >= len) {
                return false;
            }
            uint8_t c1 = buf[i + 1u];
            uint8_t c2 = buf[i + 2u];
            if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u) {
                return false;
            }
            if (c == 0xE0u && c1 < 0xA0u) {
                return false;
            }
            if (c == 0xEDu && c1 >= 0xA0u) {
                return false;
            }
            i += 3u;
        } else if ((c & 0xF8u) == 0xF0u) {
            if (c > 0xF4u || i + 3u >= len) {
                return false;
            }
            uint8_t c1 = buf[i + 1u];
            uint8_t c2 = buf[i + 2u];
            uint8_t c3 = buf[i + 3u];
            if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u || (c3 & 0xC0u) != 0x80u) {
                return false;
            }
            if (c == 0xF0u && c1 < 0x90u) {
                return false;
            }
            if (c == 0xF4u && c1 >= 0x90u) {
                return false;
            }
            i += 4u;
        } else {
            return false;
        }
    }
    return true;
}

bool ob_is_valid_map_key_wt(uint8_t wt) {
    switch (wt) {
    case OB_WIRE_UINT:
    case OB_WIRE_SINT:
    case OB_WIRE_BOOL_FALSE:
    case OB_WIRE_FIXED32:
    case OB_WIRE_FIXED64:
    case OB_WIRE_SFIXED32:
    case OB_WIRE_SFIXED64:
    case OB_WIRE_STRING:
        return true;
    default:
        return false;
    }
}

bool ob_is_valid_map_val_wt(uint8_t wt) {
    return wt <= OB_WIRE_EXTENDED && wt != OB_WIRE_BOOL_TRUE;
}

void ob_decode_state_init(ob_decode_state_t *st) {
    st->max_depth = OB_MAX_NESTING_DEPTH;
    st->max_message_bytes = OB_MAX_MESSAGE_BYTES;
    st->max_total_elements = OB_MAX_TOTAL_ELEMENTS;
    st->total_elements = 0;
}

ob_status_t ob_read_len_slice(const uint8_t *buf, size_t len, size_t pos, uint64_t min_len,
                              const uint8_t **slice_ptr, size_t *slice_len, size_t *next_pos) {
    if (pos >= len) {
        return OB_ERR_TRUNCATED;
    }
    uint64_t blen = 0;
    ob_status_t err = OB_OK;
    size_t vn = ob_varint_decode(buf + pos, len - pos, &blen, &err);
    if (vn == 0) {
        return err;
    }
    pos += vn;
    if (blen < min_len || blen > (uint64_t)(len - pos)) {
        return OB_ERR_TRUNCATED;
    }
    *slice_ptr = buf + pos;
    *slice_len = (size_t)blen;
    *next_pos = pos + (size_t)blen;
    return OB_OK;
}

ob_status_t ob_read_str_slice(const uint8_t *buf, size_t len, size_t pos, const uint8_t **slice_ptr,
                              size_t *slice_len, size_t *next_pos) {
    ob_status_t st = ob_read_len_slice(buf, len, pos, 0, slice_ptr, slice_len, next_pos);
    if (st != OB_OK) {
        return st;
    }
    if (!ob_valid_utf8(*slice_ptr, *slice_len)) {
        return OB_ERR_INVALID_UTF8;
    }
    return OB_OK;
}

bool ob_parse_array_header(const uint8_t *body, size_t body_len, ob_array_hdr_t *hdr) {
    if (body_len < 2u) {
        return false;
    }
    uint8_t elem = body[0];
    if (elem > OB_WIRE_EXTENDED || elem == OB_WIRE_BOOL_TRUE) {
        return false;
    }
    uint64_t count = 0;
    ob_status_t err = OB_OK;
    size_t vn = ob_varint_decode(body + 1u, body_len - 1u, &count, &err);
    if (vn == 0) {
        return false;
    }
    size_t pos = 1u + vn;
    size_t remaining = body_len - pos;
    size_t width = 0;
    switch (elem) {
    case OB_WIRE_BOOL_FALSE:
        width = 1u;
        break;
    case OB_WIRE_FIXED32:
    case OB_WIRE_SFIXED32:
    case OB_WIRE_FLOAT32:
        width = 4u;
        break;
    case OB_WIRE_FIXED64:
    case OB_WIRE_SFIXED64:
    case OB_WIRE_FLOAT64:
        width = 8u;
        break;
    default:
        break;
    }
    if (width > 0) {
        if ((remaining % width) != 0 || count != (uint64_t)(remaining / width)) {
            return false;
        }
    } else {
        if ((count == 0 && remaining != 0) || count > (uint64_t)remaining) {
            return false;
        }
    }
    hdr->elem_wt = elem;
    hdr->count = (size_t)count;
    hdr->body_pos = pos;
    return true;
}

bool ob_parse_map_header(const uint8_t *body, size_t body_len, ob_map_hdr_t *hdr) {
    if (body_len < 3u) {
        return false;
    }
    uint8_t kwt = body[0];
    uint8_t vwt = body[1];
    if (!ob_is_valid_map_key_wt(kwt) || !ob_is_valid_map_val_wt(vwt)) {
        return false;
    }
    uint64_t count = 0;
    ob_status_t err = OB_OK;
    size_t vn = ob_varint_decode(body + 2u, body_len - 2u, &count, &err);
    if (vn == 0) {
        return false;
    }
    size_t pos = 2u + vn;
    size_t remaining = body_len - pos;
    if ((count == 0 && remaining != 0) || count > (uint64_t)(remaining / 2u)) {
        return false;
    }
    hdr->key_wt = kwt;
    hdr->val_wt = vwt;
    hdr->count = (size_t)count;
    hdr->body_pos = pos;
    return true;
}

ob_status_t ob_skip_value_fast(const uint8_t *buf, size_t len, size_t pos, uint8_t wt,
                               size_t *next_pos) {
    if (pos > len) {
        return OB_ERR_TRUNCATED;
    }
    switch (wt) {
    case OB_WIRE_UINT:
    case OB_WIRE_SINT: {
        uint64_t dummy = 0;
        ob_status_t err = OB_OK;
        size_t vn = ob_varint_decode(buf + pos, len - pos, &dummy, &err);
        if (vn == 0) {
            return err;
        }
        *next_pos = pos + vn;
        return OB_OK;
    }
    case OB_WIRE_BOOL_FALSE:
    case OB_WIRE_BOOL_TRUE:
        *next_pos = pos;
        return OB_OK;
    case OB_WIRE_FIXED32:
    case OB_WIRE_SFIXED32:
    case OB_WIRE_FLOAT32:
        if (len - pos < 4u) {
            return OB_ERR_TRUNCATED;
        }
        *next_pos = pos + 4u;
        return OB_OK;
    case OB_WIRE_FIXED64:
    case OB_WIRE_SFIXED64:
    case OB_WIRE_FLOAT64:
        if (len - pos < 8u) {
            return OB_ERR_TRUNCATED;
        }
        *next_pos = pos + 8u;
        return OB_OK;
    case OB_WIRE_STRING:
    case OB_WIRE_BYTES:
    case OB_WIRE_SUBMSG:
    case OB_WIRE_ARRAY:
    case OB_WIRE_MAP:
    case OB_WIRE_EXTENDED: {
        uint64_t min_len = (wt == OB_WIRE_EXTENDED) ? 1u
                           : (wt == OB_WIRE_ARRAY)  ? 2u
                           : (wt == OB_WIRE_MAP)    ? 3u
                                                    : 0u;
        const uint8_t *sp = NULL;
        size_t slen = 0;
        ob_status_t st = ob_read_len_slice(buf, len, pos, min_len, &sp, &slen, next_pos);
        if (st != OB_OK) {
            return (wt == OB_WIRE_EXTENDED && st == OB_ERR_TRUNCATED) ? OB_ERR_WIRE_EXTENDED : st;
        }
        if (wt == OB_WIRE_ARRAY) {
            ob_array_hdr_t ah;
            if (!ob_parse_array_header(sp, slen, &ah)) {
                return OB_ERR_INVALID_CONTAINER;
            }
        } else if (wt == OB_WIRE_MAP) {
            ob_map_hdr_t mh;
            if (!ob_parse_map_header(sp, slen, &mh)) {
                return OB_ERR_INVALID_CONTAINER;
            }
        }
        return OB_OK;
    }
    default:
        return OB_ERR_INVALID_TAG;
    }
}

static ob_status_t validate_container_entry(const uint8_t *body, size_t body_len, size_t p,
                                            uint8_t wt, uint32_t depth, ob_decode_state_t *st,
                                            size_t *next_p) {
    if (wt == OB_WIRE_BOOL_FALSE) {
        if (p >= body_len) {
            return OB_ERR_TRUNCATED;
        }
        if (body[p] > 1u) {
            return OB_ERR_INVALID_BOOL;
        }
        *next_p = p + 1u;
        return OB_OK;
    }
    return ob_validate_value(body, body_len, p, wt, depth, st, next_p);
}

static ob_status_t validate_field0_slice(const uint8_t *data, size_t len, uint32_t depth,
                                         ob_decode_state_t *st) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    if (len > st->max_message_bytes) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        ob_status_t err = OB_OK;
        size_t tn = ob_varint_decode(data + pos, len - pos, &tag, &err);
        if (tn == 0) {
            return err;
        }
        if ((tag >> 4) > OB_MAX_FIELD_NUM) {
            return OB_ERR_INVALID_TAG;
        }
        pos += tn;
        uint32_t fnum = (uint32_t)(tag >> 4);
        uint8_t wt = (uint8_t)(tag & 0x0Fu);
        if (fnum == 0) {
            return OB_ERR_FIELD0_INVALID;
        }
        if (fnum == 1u) {
            if (wt != OB_WIRE_STRING) {
                return OB_ERR_FIELD0_INVALID;
            }
            const uint8_t *sp = NULL;
            size_t slen = 0;
            err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
            if (err != OB_OK) {
                return err;
            }
        } else if (fnum == 2u) {
            if (wt != OB_WIRE_MAP) {
                return OB_ERR_FIELD0_INVALID;
            }
            if (depth + 1u > st->max_depth) {
                return OB_ERR_DEPTH_EXCEEDED;
            }
            const uint8_t *body = NULL;
            size_t body_len = 0;
            err = ob_read_len_slice(data, len, pos, 3u, &body, &body_len, &pos);
            if (err != OB_OK) {
                return err;
            }
            ob_map_hdr_t mh;
            if (!ob_parse_map_header(body, body_len, &mh) || mh.key_wt != OB_WIRE_UINT ||
                mh.val_wt != OB_WIRE_STRING) {
                return OB_ERR_FIELD0_INVALID;
            }
            if (!ob_charge_elements(st, mh.count)) {
                return OB_ERR_LIMIT_EXCEEDED;
            }
            size_t p = mh.body_pos;
            for (size_t i = 0; i < mh.count; i++) {
                uint64_t k = 0;
                size_t kn = ob_varint_decode(body + p, body_len - p, &k, &err);
                if (kn == 0) {
                    return err;
                }
                if (k == 0 || k > OB_MAX_FIELD_NUM) {
                    return OB_ERR_FIELD0_INVALID;
                }
                p += kn;
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(body, body_len, p, &sp, &slen, &p);
                if (err != OB_OK) {
                    return err;
                }
            }
            if (p != body_len) {
                return OB_ERR_TRAILING_BYTES;
            }
        } else if (fnum == 3u) {
            if (wt != OB_WIRE_MAP) {
                return OB_ERR_FIELD0_INVALID;
            }
            if (depth + 1u > st->max_depth) {
                return OB_ERR_DEPTH_EXCEEDED;
            }
            const uint8_t *body = NULL;
            size_t body_len = 0;
            err = ob_read_len_slice(data, len, pos, 3u, &body, &body_len, &pos);
            if (err != OB_OK) {
                return err;
            }
            ob_map_hdr_t mh;
            if (!ob_parse_map_header(body, body_len, &mh) || mh.key_wt != OB_WIRE_UINT ||
                mh.val_wt != OB_WIRE_SUBMSG) {
                return OB_ERR_FIELD0_INVALID;
            }
            if (!ob_charge_elements(st, mh.count)) {
                return OB_ERR_LIMIT_EXCEEDED;
            }
            size_t p = mh.body_pos;
            for (size_t i = 0; i < mh.count; i++) {
                uint64_t k = 0;
                size_t kn = ob_varint_decode(body + p, body_len - p, &k, &err);
                if (kn == 0) {
                    return err;
                }
                if (k == 0 || k > OB_MAX_FIELD_NUM) {
                    return OB_ERR_FIELD0_INVALID;
                }
                p += kn;
                const uint8_t *cptr = NULL;
                size_t clen = 0;
                err = ob_read_len_slice(body, body_len, p, 0, &cptr, &clen, &p);
                if (err != OB_OK) {
                    return err;
                }
                err = validate_field0_slice(cptr, clen, depth + 2u, st);
                if (err != OB_OK) {
                    return err;
                }
            }
            if (p != body_len) {
                return OB_ERR_TRAILING_BYTES;
            }
        } else {
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                return err;
            }
        }
    }
    return OB_OK;
}

ob_status_t ob_validate_field0(const uint8_t *buf, size_t len, size_t pos, uint8_t wt,
                               uint32_t depth, ob_decode_state_t *st, size_t *next_pos) {
    if (wt != OB_WIRE_SUBMSG) {
        return OB_ERR_FIELD0_INVALID;
    }
    const uint8_t *body = NULL;
    size_t body_len = 0;
    ob_status_t err = ob_read_len_slice(buf, len, pos, 0, &body, &body_len, next_pos);
    if (err != OB_OK) {
        return err;
    }
    return validate_field0_slice(body, body_len, depth + 1u, st);
}

ob_status_t ob_validate_value(const uint8_t *buf, size_t len, size_t pos, uint8_t wt,
                              uint32_t depth, ob_decode_state_t *st, size_t *next_pos) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    if (pos > len) {
        return OB_ERR_TRUNCATED;
    }
    if (wt == OB_WIRE_STRING) {
        const uint8_t *sp = NULL;
        size_t slen = 0;
        return ob_read_str_slice(buf, len, pos, &sp, &slen, next_pos);
    }
    if (wt == OB_WIRE_SUBMSG) {
        const uint8_t *sub = NULL;
        size_t sub_len = 0;
        ob_status_t err = ob_read_len_slice(buf, len, pos, 0, &sub, &sub_len, next_pos);
        if (err != OB_OK) {
            return err;
        }
        if (sub_len > st->max_message_bytes) {
            return OB_ERR_LIMIT_EXCEEDED;
        }
        return ob_validate_message(sub, sub_len, depth + 1u, st);
    }
    if (wt == OB_WIRE_ARRAY) {
        if (depth + 1u > st->max_depth) {
            return OB_ERR_DEPTH_EXCEEDED;
        }
        const uint8_t *body = NULL;
        size_t body_len = 0;
        ob_status_t err = ob_read_len_slice(buf, len, pos, 2u, &body, &body_len, next_pos);
        if (err != OB_OK) {
            return err;
        }
        ob_array_hdr_t ah;
        if (!ob_parse_array_header(body, body_len, &ah)) {
            return OB_ERR_INVALID_CONTAINER;
        }
        if (!ob_charge_elements(st, ah.count)) {
            return OB_ERR_LIMIT_EXCEEDED;
        }
        size_t p = ah.body_pos;
        if (ah.elem_wt == OB_WIRE_BOOL_FALSE) {
            if (!ob_all_valid_bools_simd(body + p, ah.count)) {
                return OB_ERR_INVALID_BOOL;
            }
            return OB_OK;
        }
        if (ah.elem_wt == OB_WIRE_FIXED32 || ah.elem_wt == OB_WIRE_SFIXED32 ||
            ah.elem_wt == OB_WIRE_FLOAT32 || ah.elem_wt == OB_WIRE_FIXED64 ||
            ah.elem_wt == OB_WIRE_SFIXED64 || ah.elem_wt == OB_WIRE_FLOAT64) {
            return OB_OK;
        }
        if (ah.elem_wt == OB_WIRE_UINT || ah.elem_wt == OB_WIRE_SINT) {
            size_t i = 0;
            while (i < ah.count) {
                size_t rem_c = ah.count - i;
                size_t rem_b = body_len - p;
                size_t lim = rem_c < rem_b ? rem_c : rem_b;
                if (lim >= 8u && (body[p] & 1u) != 0u) {
                    size_t k = ob_validate_1b_varints_simd(body + p, lim);
                    if (k > 0) {
                        p += k;
                        i += k;
                        continue;
                    }
                }
                err = validate_container_entry(body, body_len, p, ah.elem_wt, depth + 1u, st, &p);
                if (err != OB_OK) {
                    return err;
                }
                i++;
            }
            if (p != body_len) {
                return OB_ERR_TRAILING_BYTES;
            }
            return OB_OK;
        }
        if (ah.elem_wt == OB_WIRE_STRING && ah.count >= 4u && body_len - p >= 16u &&
            ob_is_ascii_simd(body + p, body_len - p)) {
            for (size_t i = 0; i < ah.count; i++) {
                uint64_t slen = 0;
                size_t sn = ob_varint_decode_fast(body + p, body_len - p, &slen);
                if (sn == 0 || slen > (uint64_t)(body_len - p - sn)) {
                    return OB_ERR_TRUNCATED;
                }
                p += sn + (size_t)slen;
            }
            if (p != body_len) {
                return OB_ERR_TRAILING_BYTES;
            }
            return OB_OK;
        }
        for (size_t i = 0; i < ah.count; i++) {
            err = validate_container_entry(body, body_len, p, ah.elem_wt, depth + 1u, st, &p);
            if (err != OB_OK) {
                return err;
            }
        }
        if (p != body_len) {
            return OB_ERR_TRAILING_BYTES;
        }
        return OB_OK;
    }
    if (wt == OB_WIRE_MAP) {
        if (depth + 1u > st->max_depth) {
            return OB_ERR_DEPTH_EXCEEDED;
        }
        const uint8_t *body = NULL;
        size_t body_len = 0;
        ob_status_t err = ob_read_len_slice(buf, len, pos, 3u, &body, &body_len, next_pos);
        if (err != OB_OK) {
            return err;
        }
        ob_map_hdr_t mh;
        if (!ob_parse_map_header(body, body_len, &mh)) {
            return OB_ERR_INVALID_CONTAINER;
        }
        if (!ob_charge_elements(st, mh.count)) {
            return OB_ERR_LIMIT_EXCEEDED;
        }
        size_t p = mh.body_pos;
        for (size_t i = 0; i < mh.count; i++) {
            err = validate_container_entry(body, body_len, p, mh.key_wt, depth + 1u, st, &p);
            if (err != OB_OK) {
                return err;
            }
            err = validate_container_entry(body, body_len, p, mh.val_wt, depth + 1u, st, &p);
            if (err != OB_OK) {
                return err;
            }
        }
        if (p != body_len) {
            return OB_ERR_TRAILING_BYTES;
        }
        return OB_OK;
    }
    if (wt == OB_WIRE_EXTENDED) {
        const uint8_t *body = NULL;
        size_t body_len = 0;
        ob_status_t err = ob_read_len_slice(buf, len, pos, 1u, &body, &body_len, next_pos);
        if (err != OB_OK) {
            return OB_ERR_WIRE_EXTENDED;
        }
        return OB_OK;
    }
    return ob_skip_value_fast(buf, len, pos, wt, next_pos);
}

ob_status_t ob_validate_message(const uint8_t *buf, size_t len, uint32_t depth,
                                ob_decode_state_t *st) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    if (len > st->max_message_bytes) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        ob_status_t err = OB_OK;
        size_t tn = ob_varint_decode(buf + pos, len - pos, &tag, &err);
        if (tn == 0) {
            return err;
        }
        if ((tag >> 4) > OB_MAX_FIELD_NUM) {
            return OB_ERR_INVALID_TAG;
        }
        pos += tn;
        uint32_t fnum = (uint32_t)(tag >> 4);
        uint8_t wt = (uint8_t)(tag & 0x0Fu);
        if (fnum == 0) {
            err = ob_validate_field0(buf, len, pos, wt, depth, st, &pos);
        } else {
            err = ob_validate_value(buf, len, pos, wt, depth, st, &pos);
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}
