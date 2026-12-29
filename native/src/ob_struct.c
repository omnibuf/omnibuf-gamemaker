#include "ob_internal.h"

#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Internal Helpers for Struct Strings, Bytes, Arrays, Maps, and Field #0
 * ========================================================================= */

static void ob_str_free(ob_str_t *s) {
    free(s->data);
    s->data = NULL;
    s->len = 0;
}

static bool ob_str_assign(ob_str_t *s, const uint8_t *src, size_t len) {
    char *copy = (char *)malloc(len + 1u);
    if (copy == NULL) {
        return false;
    }
    if (len > 0) {
        memcpy(copy, src, len);
    }
    copy[len] = '\0';
    free(s->data);
    s->data = copy;
    s->len = len;
    return true;
}

static void ob_bytes_free(ob_bytes_t *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
}

static bool ob_bytes_assign(ob_bytes_t *b, const uint8_t *src, size_t len) {
    uint8_t *copy = NULL;
    if (len > 0) {
        copy = (uint8_t *)malloc(len);
        if (copy == NULL) {
            return false;
        }
        memcpy(copy, src, len);
    }
    free(b->data);
    b->data = copy;
    b->len = len;
    return true;
}

static void ob_map_str_u64_free(ob_map_str_u64_t *m) {
    for (size_t i = 0; i < m->len; i++) {
        ob_str_free(&m->items[i].key);
    }
    free(m->items);
    m->items = NULL;
    m->len = 0;
    m->cap = 0;
}

static bool ob_map_str_u64_set(ob_map_str_u64_t *m, const uint8_t *k, size_t klen, uint64_t v) {
    for (size_t i = 0; i < m->len; i++) {
        if (m->items[i].key.len == klen &&
            (klen == 0 || memcmp(m->items[i].key.data, k, klen) == 0)) {
            m->items[i].val = v;
            return true;
        }
    }
    if (m->len == m->cap) {
        size_t ncap = m->cap == 0 ? 8u : m->cap * 2u;
        ob_map_str_u64_entry_t *next =
            (ob_map_str_u64_entry_t *)realloc(m->items, ncap * sizeof(ob_map_str_u64_entry_t));
        if (next == NULL) {
            return false;
        }
        m->items = next;
        m->cap = ncap;
    }
    m->items[m->len].key.data = NULL;
    m->items[m->len].key.len = 0;
    if (!ob_str_assign(&m->items[m->len].key, k, klen)) {
        return false;
    }
    m->items[m->len].val = v;
    m->len++;
    return true;
}

static int map_entry_cmp(const void *a, const void *b) {
    const ob_map_str_u64_entry_t *ea = (const ob_map_str_u64_entry_t *)a;
    const ob_map_str_u64_entry_t *eb = (const ob_map_str_u64_entry_t *)b;
    return ob_bytes_cmp((const uint8_t *)ea->key.data, ea->key.len, (const uint8_t *)eb->key.data,
                        eb->key.len);
}

static ob_status_t encode_map_str_u64_opt(ob_buf_t *out, uint32_t fnum, const ob_map_str_u64_t *m,
                                          bool emit_empty) {
    if (m->len == 0 && !emit_empty) {
        return OB_OK;
    }
    ob_map_str_u64_entry_t *sorted = NULL;
    if (m->len > 0) {
        sorted = (ob_map_str_u64_entry_t *)malloc(m->len * sizeof(ob_map_str_u64_entry_t));
        if (sorted == NULL) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        memcpy(sorted, m->items, m->len * sizeof(ob_map_str_u64_entry_t));
        if (m->len > 1u) {
            qsort(sorted, m->len, sizeof(ob_map_str_u64_entry_t), map_entry_cmp);
        }
    }

    if (!ob_buf_append_tag(out, fnum, OB_WIRE_MAP)) {
        free(sorted);
        return OB_ERR_OUT_OF_MEMORY;
    }
    size_t lp = ob_buf_begin_container(out);
    if (!ob_buf_push(out, OB_WIRE_STRING) || !ob_buf_push(out, OB_WIRE_UINT) ||
        !ob_buf_append_varint(out, (uint64_t)m->len)) {
        free(sorted);
        return OB_ERR_OUT_OF_MEMORY;
    }
    for (size_t i = 0; i < m->len; i++) {
        if (!ob_buf_append_string_payload(out, sorted[i].key.data, sorted[i].key.len) ||
            !ob_buf_append_varint(out, sorted[i].val)) {
            free(sorted);
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    free(sorted);
    return ob_buf_end_container(out, lp) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
}

static ob_status_t encode_map_str_u64(ob_buf_t *out, uint32_t fnum, const ob_map_str_u64_t *m) {
    return encode_map_str_u64_opt(out, fnum, m, false);
}

static bool ob_grow_heap_array(void **ptr, size_t *cap, size_t cur_len, size_t add_len,
                               size_t elem_size) {
    if (add_len == 0) {
        return true;
    }
    if (add_len > SIZE_MAX - cur_len) {
        return false;
    }
    size_t needed = cur_len + add_len;
    if (needed <= *cap) {
        return true;
    }
    size_t new_cap = (*cap == 0) ? needed : *cap;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = needed;
            break;
        }
        new_cap *= 2u;
    }
    if (new_cap > SIZE_MAX / elem_size) {
        return false;
    }
    void *next = realloc(*ptr, new_cap * elem_size);
    if (next == NULL) {
        return false;
    }
    *ptr = next;
    *cap = new_cap;
    return true;
}

static bool ob_grow_arena_array(ob_arena_t *arena, void **ptr, size_t *cap, size_t cur_len,
                                size_t add_len, size_t elem_size, size_t align) {
    if (add_len == 0) {
        return true;
    }
    if (add_len > SIZE_MAX - cur_len) {
        return false;
    }
    size_t needed = cur_len + add_len;
    if (needed <= *cap) {
        return true;
    }
    size_t new_cap = (*cap == 0) ? needed : *cap;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = needed;
            break;
        }
        new_cap *= 2u;
    }
    if (new_cap > SIZE_MAX / elem_size) {
        return false;
    }
    void *next = ob_arena_alloc(arena, new_cap * elem_size, align);
    if (next == NULL) {
        return false;
    }
    if (cur_len > 0) {
        memcpy(next, *ptr, cur_len * elem_size);
    }
    *ptr = next;
    *cap = new_cap;
    return true;
}

static ob_status_t decode_str_arr_body(const uint8_t *body, size_t body_len, ob_str_t **arr,
                                       size_t *arr_len, size_t *arr_cap, ob_decode_state_t *st) {
    ob_array_hdr_t ah;
    if (!ob_parse_array_header(body, body_len, &ah) || ah.elem_wt != OB_WIRE_STRING) {
        return OB_ERR_INVALID_CONTAINER;
    }
    if (!ob_charge_elements(st, ah.count)) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    if (ah.count == 0) {
        return OB_OK;
    }
    void *raw_arr = (void *)(*arr);
    if (!ob_grow_heap_array(&raw_arr, arr_cap, *arr_len, ah.count, sizeof(ob_str_t))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    *arr = (ob_str_t *)raw_arr;
    size_t p = ah.body_pos;
    for (size_t i = 0; i < ah.count; i++) {
        const uint8_t *sp = NULL;
        size_t slen = 0;
        ob_status_t err = ob_read_str_slice(body, body_len, p, &sp, &slen, &p);
        if (err != OB_OK) {
            return err;
        }
        (*arr)[*arr_len].data = NULL;
        (*arr)[*arr_len].len = 0;
        if (!ob_str_assign(&(*arr)[*arr_len], sp, slen)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        (*arr_len)++;
    }
    return (p == body_len) ? OB_OK : OB_ERR_TRAILING_BYTES;
}

static ob_status_t decode_u32_arr_body(const uint8_t *body, size_t body_len, uint32_t **arr,
                                       size_t *arr_len, size_t *arr_cap, ob_decode_state_t *st) {
    ob_array_hdr_t ah;
    if (!ob_parse_array_header(body, body_len, &ah) || ah.elem_wt != OB_WIRE_UINT) {
        return OB_ERR_INVALID_CONTAINER;
    }
    if (!ob_charge_elements(st, ah.count)) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    if (ah.count == 0) {
        return OB_OK;
    }
    size_t old_len = *arr_len;
    void *raw_arr = (void *)(*arr);
    if (!ob_grow_heap_array(&raw_arr, arr_cap, old_len, ah.count, sizeof(uint32_t))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    *arr = (uint32_t *)raw_arr;
    uint32_t *dst = (*arr) + old_len;
    size_t p = ah.body_pos;
    size_t i = 0;
    while (i < ah.count) {
        size_t rem_c = ah.count - i;
        size_t rem_b = body_len - p;
        size_t lim = rem_c < rem_b ? rem_c : rem_b;
        if (lim >= 8u && (body[p] & 1u) != 0u) {
            size_t k = ob_decode_1b_varints_u32_simd(body + p, dst + i, lim);
            if (k > 0) {
                p += k;
                i += k;
                continue;
            }
        }
        uint64_t v = 0;
        ob_status_t err = OB_OK;
        size_t vn = ob_varint_decode(body + p, body_len - p, &v, &err);
        if (vn == 0) {
            *arr_len = old_len + i;
            return err;
        }
        p += vn;
        dst[i++] = (uint32_t)v;
    }
    *arr_len = old_len + ah.count;
    return (p == body_len) ? OB_OK : OB_ERR_TRAILING_BYTES;
}

static ob_status_t decode_map_str_u64_body(const uint8_t *body, size_t body_len,
                                           ob_map_str_u64_t *m, ob_decode_state_t *st) {
    ob_map_hdr_t mh;
    if (!ob_parse_map_header(body, body_len, &mh) || mh.key_wt != OB_WIRE_STRING ||
        mh.val_wt != OB_WIRE_UINT) {
        return OB_ERR_INVALID_CONTAINER;
    }
    if (!ob_charge_elements(st, mh.count)) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    size_t p = mh.body_pos;
    for (size_t i = 0; i < mh.count; i++) {
        const uint8_t *kp = NULL;
        size_t klen = 0;
        ob_status_t err = ob_read_str_slice(body, body_len, p, &kp, &klen, &p);
        if (err != OB_OK) {
            return err;
        }
        uint64_t v = 0;
        size_t vn = ob_varint_decode(body + p, body_len - p, &v, &err);
        if (vn == 0) {
            return err;
        }
        p += vn;
        if (!ob_map_str_u64_set(m, kp, klen, v)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    return (p == body_len) ? OB_OK : OB_ERR_TRAILING_BYTES;
}

/* Field #0 SchemaMeta builder helper */
typedef struct ob_f0_field {
    uint32_t num;
    const char *name;
} ob_f0_field_t;

typedef struct ob_f0_child {
    uint32_t num;
    const char *type_name;
    const ob_f0_field_t *fields;
    size_t field_count;
} ob_f0_child_t;

static bool append_f0_body(ob_buf_t *out, const char *type_name, const ob_f0_field_t *fields,
                           size_t field_count, const ob_f0_child_t *children, size_t child_count) {
    if (type_name != NULL && type_name[0] != '\0') {
        if (!ob_buf_push(out, 0x35u) ||
            !ob_buf_append_string_payload(out, type_name, strlen(type_name))) {
            return false;
        }
    }
    if (field_count > 0) {
        if (!ob_buf_push(out, 0x5Du)) {
            return false;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_UINT) || !ob_buf_push(out, OB_WIRE_STRING) ||
            !ob_buf_append_varint(out, (uint64_t)field_count)) {
            return false;
        }
        for (size_t i = 0; i < field_count; i++) {
            if (!ob_buf_append_varint(out, fields[i].num) ||
                !ob_buf_append_string_payload(out, fields[i].name, strlen(fields[i].name))) {
                return false;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return false;
        }
    }
    if (child_count > 0) {
        if (!ob_buf_push(out, 0x7Du)) {
            return false;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_UINT) || !ob_buf_push(out, OB_WIRE_SUBMSG) ||
            !ob_buf_append_varint(out, (uint64_t)child_count)) {
            return false;
        }
        for (size_t i = 0; i < child_count; i++) {
            if (!ob_buf_append_varint(out, children[i].num)) {
                return false;
            }
            size_t clp = ob_buf_begin_container(out);
            if (!append_f0_body(out, children[i].type_name, children[i].fields,
                                children[i].field_count, NULL, 0) ||
                !ob_buf_end_container(out, clp)) {
                return false;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return false;
        }
    }
    return true;
}

static bool append_f0_block(ob_buf_t *out, const char *type_name, const ob_f0_field_t *fields,
                            size_t field_count, const ob_f0_child_t *children, size_t child_count) {
    if (!ob_buf_push(out, OB_FIELD0_TAG_BYTE)) {
        return false;
    }
    size_t lp = ob_buf_begin_container(out);
    if (!append_f0_body(out, type_name, fields, field_count, children, child_count)) {
        return false;
    }
    return ob_buf_end_container(out, lp);
}

/* =========================================================================
 * PeerUpdate / Location / Neighbor
 * ========================================================================= */

static void location_free(ob_location_t *loc) {
    ob_str_free(&loc->region);
    ob_str_free(&loc->datacenter);
    ob_str_free(&loc->city);
    loc->rack = 0;
    loc->latitude = 0.0f;
    loc->longitude = 0.0f;
}

static void neighbor_free(ob_neighbor_t *nb) {
    ob_str_free(&nb->router);
    nb->peer_asn = 0;
    nb->latency_us = 0;
    nb->established = false;
}

void ob_peer_update_free(ob_peer_update_t *m) {
    if (m == NULL) {
        return;
    }
    ob_str_free(&m->router_id);
    for (size_t i = 0; i < m->tags_len; i++) {
        ob_str_free(&m->tags[i]);
    }
    free(m->tags);
    free(m->prefixes);
    location_free(&m->location);
    for (size_t i = 0; i < m->neighbors_len; i++) {
        neighbor_free(&m->neighbors[i]);
    }
    free(m->neighbors);
    memset(m, 0, sizeof(*m));
}

static ob_status_t location_decode_inner(const uint8_t *data, size_t len, uint32_t depth,
                                         ob_decode_state_t *st, ob_location_t *out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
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
            err = ob_validate_field0(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
        case 2u:
        case 3u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK) {
                    ob_str_t *dst = (fnum == 1u)   ? &out->region
                                    : (fnum == 2u) ? &out->datacenter
                                                   : &out->city;
                    if (!ob_str_assign(dst, sp, slen)) {
                        return OB_ERR_OUT_OF_MEMORY;
                    }
                }
            }
            break;
        case 4u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->rack = (uint32_t)v;
            }
            break;
        case 5u:
        case 6u:
            if (wt != OB_WIRE_FLOAT32) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                if (len - pos < 4u) {
                    return OB_ERR_TRUNCATED;
                }
                float f = ob_bits_to_f32(ob_read_u32_le(data + pos));
                pos += 4u;
                if (fnum == 5u) {
                    out->latitude = f;
                } else {
                    out->longitude = f;
                }
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            break;
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}

static ob_status_t neighbor_decode_inner(const uint8_t *data, size_t len, uint32_t depth,
                                         ob_decode_state_t *st, ob_neighbor_t *out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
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
            err = ob_validate_field0(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
        case 3u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                if (fnum == 1u) {
                    out->peer_asn = (uint32_t)v;
                } else {
                    out->latency_us = (uint32_t)v;
                }
            }
            break;
        case 2u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK && !ob_str_assign(&out->router, sp, slen)) {
                    return OB_ERR_OUT_OF_MEMORY;
                }
            }
            break;
        case 4u:
            if (wt == OB_WIRE_BOOL_TRUE || wt == OB_WIRE_BOOL_FALSE) {
                out->established = (wt == OB_WIRE_BOOL_TRUE);
            } else {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            break;
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}

static inline bool ob_str_dup_fresh(ob_str_t *dst, const uint8_t *src, size_t len) {
    char *copy = (char *)malloc(len + 1u);
    if (OB_UNLIKELY(copy == NULL)) {
        return false;
    }
    if (len > 0) {
        memcpy(copy, src, len);
    }
    copy[len] = '\0';
    dst->data = copy;
    dst->len = len;
    return true;
}

static bool location_decode_canonical_fast(const uint8_t *data, size_t len, ob_location_t *out) {
    const uint8_t *p = data;
    const uint8_t *end = data + len;

    const uint8_t *reg_p = NULL;
    size_t reg_n = 0;
    const uint8_t *dc_p = NULL;
    size_t dc_n = 0;
    const uint8_t *city_p = NULL;
    size_t city_n = 0;
    uint32_t rack = 0;
    float lat = 0.0f;
    float lon = 0.0f;

    if (p < end && *p == 0x35u) {
        p++;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        if (OB_UNLIKELY(!ob_is_ascii_simd(p, (size_t)slen))) {
            return false;
        }
        reg_p = p;
        reg_n = (size_t)slen;
        p += reg_n;
    }
    if (p < end && *p == 0x55u) {
        p++;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        if (OB_UNLIKELY(!ob_is_ascii_simd(p, (size_t)slen))) {
            return false;
        }
        dc_p = p;
        dc_n = (size_t)slen;
        p += dc_n;
    }
    if (p < end && *p == 0x75u) {
        p++;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        if (OB_UNLIKELY(!ob_is_ascii_simd(p, (size_t)slen))) {
            return false;
        }
        city_p = p;
        city_n = (size_t)slen;
        p += city_n;
    }
    if (p < end && *p == 0x81u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        rack = (uint32_t)v;
        p += vn;
    }
    if (p < end && *p == 0xB1u) {
        if (OB_UNLIKELY((size_t)(end - p) < 5u)) {
            return false;
        }
        lat = ob_bits_to_f32(ob_load_u32_unaligned(p + 1u));
        p += 5u;
    }
    if (p < end && *p == 0xD1u) {
        if (OB_UNLIKELY((size_t)(end - p) < 5u)) {
            return false;
        }
        lon = ob_bits_to_f32(ob_load_u32_unaligned(p + 1u));
        p += 5u;
    }
    if (OB_UNLIKELY(p != end)) {
        return false;
    }

    if (reg_p != NULL && !ob_str_dup_fresh(&out->region, reg_p, reg_n)) {
        return false;
    }
    if (dc_p != NULL && !ob_str_dup_fresh(&out->datacenter, dc_p, dc_n)) {
        return false;
    }
    if (city_p != NULL && !ob_str_dup_fresh(&out->city, city_p, city_n)) {
        return false;
    }
    out->rack = rack;
    out->latitude = lat;
    out->longitude = lon;
    return true;
}

static bool neighbor_decode_canonical_fast(const uint8_t *data, size_t len, ob_neighbor_t *out) {
    const uint8_t *p = data;
    const uint8_t *end = data + len;

    uint32_t peer_asn = 0;
    const uint8_t *rtr_p = NULL;
    size_t rtr_n = 0;
    uint32_t latency = 0;
    bool est = false;

    if (p < end && *p == 0x21u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        peer_asn = (uint32_t)v;
        p += vn;
    }
    if (p < end && *p == 0x55u) {
        p++;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        if (OB_UNLIKELY(!ob_is_ascii_simd(p, (size_t)slen))) {
            return false;
        }
        rtr_p = p;
        rtr_n = (size_t)slen;
        p += rtr_n;
    }
    if (p < end && *p == 0x61u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        latency = (uint32_t)v;
        p += vn;
    }
    if (p < end && (*p & 0xFDu) == 0x85u) {
        est = ((*p & 0x02u) != 0u);
        p++;
    }
    if (OB_UNLIKELY(p != end)) {
        return false;
    }

    out->peer_asn = peer_asn;
    if (rtr_p != NULL && !ob_str_dup_fresh(&out->router, rtr_p, rtr_n)) {
        return false;
    }
    out->latency_us = latency;
    out->established = est;
    return true;
}

static bool peer_update_decode_canonical_fast(const uint8_t *data, size_t len,
                                              ob_peer_update_t *out) {
    const uint8_t *p = data;
    const uint8_t *end = data + len;

    uint32_t asn = 0;
    const uint8_t *rtr_p = NULL;
    size_t rtr_n = 0;
    bool active = false;
    uint64_t uptime = 0;
    int32_t rssi = 0;
    double cpu = 0.0;
    const uint8_t *tags_body = NULL;
    size_t tags_body_len = 0;
    size_t tags_count = 0;
    const uint8_t *pref_body = NULL;
    size_t pref_body_len = 0;
    size_t pref_count = 0;
    bool has_loc = false;
    const uint8_t *loc_p = NULL;
    size_t loc_n = 0;
    const uint8_t *nb_body = NULL;
    size_t nb_body_len = 0;
    size_t nb_count = 0;
    uint64_t seq = 0;

    if (p < end && *p == 0x21u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        asn = (uint32_t)v;
        p += vn;
    }
    if (p < end && *p == 0x55u) {
        p++;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        rtr_p = p;
        rtr_n = (size_t)slen;
        p += rtr_n;
    }
    if (p < end && (*p & 0xFDu) == 0x65u) {
        active = ((*p & 0x02u) != 0u);
        p++;
    }
    if (p < end && *p == 0x81u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        uptime = v;
        p += vn;
    }
    if (p < end && *p == 0xA3u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        rssi = (int32_t)ob_zigzag_decode_inline(v);
        p += vn;
    }
    if (p < end && *p == 0xD3u) {
        if (OB_UNLIKELY((size_t)(end - p) < 9u)) {
            return false;
        }
        cpu = ob_bits_to_f64(ob_load_u64_unaligned(p + 1u));
        p += 9u;
    }
    if (p < end && *p == 0xFBu) {
        p++;
        uint64_t alen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &alen);
        if (OB_UNLIKELY(vn == 0 || alen < 2u || alen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        const uint8_t *abody = p;
        size_t ablen = (size_t)alen;
        if (OB_UNLIKELY(abody[0] != OB_WIRE_STRING)) {
            return false;
        }
        uint64_t cnt = 0;
        size_t cn = ob_varint_decode_fast(abody + 1u, ablen - 1u, &cnt);
        if (OB_UNLIKELY(cn == 0 || cnt > (uint64_t)(ablen - 1u - cn) ||
                        (cnt == 0 && ablen != 1u + cn))) {
            return false;
        }
        tags_body = abody + 1u + cn;
        tags_body_len = ablen - 1u - cn;
        tags_count = (size_t)cnt;
        p += ablen;
    }
    if ((size_t)(end - p) >= 2u && p[0] == 0x36u && p[1] == 0x02u) {
        p += 2u;
        uint64_t alen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &alen);
        if (OB_UNLIKELY(vn == 0 || alen < 2u || alen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        const uint8_t *abody = p;
        size_t ablen = (size_t)alen;
        if (OB_UNLIKELY(abody[0] != OB_WIRE_UINT)) {
            return false;
        }
        uint64_t cnt = 0;
        size_t cn = ob_varint_decode_fast(abody + 1u, ablen - 1u, &cnt);
        if (OB_UNLIKELY(cn == 0 || cnt > (uint64_t)(ablen - 1u - cn) ||
                        (cnt == 0 && ablen != 1u + cn))) {
            return false;
        }
        pref_body = abody + 1u + cn;
        pref_body_len = ablen - 1u - cn;
        pref_count = (size_t)cnt;
        p += ablen;
    }
    if ((size_t)(end - p) >= 2u && p[0] == 0x72u && p[1] == 0x02u) {
        p += 2u;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        has_loc = true;
        loc_p = p;
        loc_n = (size_t)slen;
        p += loc_n;
    }
    if ((size_t)(end - p) >= 2u && p[0] == 0xB6u && p[1] == 0x02u) {
        p += 2u;
        uint64_t alen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &alen);
        if (OB_UNLIKELY(vn == 0 || alen < 2u || alen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        const uint8_t *abody = p;
        size_t ablen = (size_t)alen;
        if (OB_UNLIKELY(abody[0] != OB_WIRE_SUBMSG)) {
            return false;
        }
        uint64_t cnt = 0;
        size_t cn = ob_varint_decode_fast(abody + 1u, ablen - 1u, &cnt);
        if (OB_UNLIKELY(cn == 0 || cnt > (uint64_t)(ablen - 1u - cn) ||
                        (cnt == 0 && ablen != 1u + cn))) {
            return false;
        }
        nb_body = abody + 1u + cn;
        nb_body_len = ablen - 1u - cn;
        nb_count = (size_t)cnt;
        p += ablen;
    }
    if ((size_t)(end - p) >= 2u && p[0] == 0xC2u && p[1] == 0x02u) {
        p += 2u;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        seq = v;
        p += vn;
    }

    if (OB_UNLIKELY(p != end)) {
        return false;
    }
    if (OB_UNLIKELY(tags_count > OB_MAX_TOTAL_ELEMENTS ||
                    pref_count > OB_MAX_TOTAL_ELEMENTS - tags_count ||
                    nb_count > OB_MAX_TOTAL_ELEMENTS - tags_count - pref_count)) {
        return false;
    }
    if (rtr_p != NULL && OB_UNLIKELY(!ob_is_ascii_simd(rtr_p, rtr_n))) {
        return false;
    }
    if (tags_count > 0 && OB_UNLIKELY(!ob_is_ascii_simd(tags_body, tags_body_len))) {
        return false;
    }

    out->asn = asn;
    out->active = active;
    out->uptime_sec = uptime;
    out->rssi_dbm = rssi;
    out->cpu_load = cpu;
    out->sequence = seq;

    if (rtr_p != NULL && !ob_str_dup_fresh(&out->router_id, rtr_p, rtr_n)) {
        goto fail;
    }

    if (tags_count > 0) {
        out->tags = (ob_str_t *)calloc(tags_count, sizeof(ob_str_t));
        if (OB_UNLIKELY(out->tags == NULL)) {
            goto fail;
        }
        size_t tp = 0;
        for (size_t i = 0; i < tags_count; i++) {
            uint64_t slen = 0;
            size_t vn = ob_varint_decode_fast(tags_body + tp, tags_body_len - tp, &slen);
            if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(tags_body_len - tp - vn))) {
                goto fail;
            }
            tp += vn;
            if (!ob_str_dup_fresh(&out->tags[i], tags_body + tp, (size_t)slen)) {
                goto fail;
            }
            out->tags_len = i + 1u;
            tp += (size_t)slen;
        }
        if (OB_UNLIKELY(tp != tags_body_len)) {
            goto fail;
        }
    }

    if (pref_count > 0) {
        out->prefixes = (uint32_t *)malloc(pref_count * sizeof(uint32_t));
        if (OB_UNLIKELY(out->prefixes == NULL)) {
            goto fail;
        }
        out->prefixes_len = pref_count;
        size_t pp = 0;
        size_t i = 0;
        while (i < pref_count) {
            size_t rem_c = pref_count - i;
            size_t rem_b = pref_body_len - pp;
            size_t lim = rem_c < rem_b ? rem_c : rem_b;
            if (lim >= 8u && (pref_body[pp] & 1u) != 0u) {
                size_t k = ob_decode_1b_varints_u32_simd(pref_body + pp, out->prefixes + i, lim);
                if (k > 0) {
                    pp += k;
                    i += k;
                    continue;
                }
            }
            uint64_t v = 0;
            size_t vn = ob_varint_decode_fast(pref_body + pp, pref_body_len - pp, &v);
            if (OB_UNLIKELY(vn == 0)) {
                goto fail;
            }
            pp += vn;
            out->prefixes[i++] = (uint32_t)v;
        }
        if (OB_UNLIKELY(pp != pref_body_len)) {
            goto fail;
        }
    }

    if (has_loc) {
        out->has_location = true;
        if (!location_decode_canonical_fast(loc_p, loc_n, &out->location)) {
            goto fail;
        }
    }

    if (nb_count > 0) {
        out->neighbors = (ob_neighbor_t *)calloc(nb_count, sizeof(ob_neighbor_t));
        if (OB_UNLIKELY(out->neighbors == NULL)) {
            goto fail;
        }
        size_t np = 0;
        for (size_t i = 0; i < nb_count; i++) {
            uint64_t slen = 0;
            size_t vn = ob_varint_decode_fast(nb_body + np, nb_body_len - np, &slen);
            if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(nb_body_len - np - vn))) {
                goto fail;
            }
            np += vn;
            out->neighbors_len = i + 1u;
            if (!neighbor_decode_canonical_fast(nb_body + np, (size_t)slen, &out->neighbors[i])) {
                goto fail;
            }
            np += (size_t)slen;
        }
        if (OB_UNLIKELY(np != nb_body_len)) {
            goto fail;
        }
    }
    return true;

fail:
    ob_peer_update_free(out);
    return false;
}

ob_status_t ob_peer_update_decode(const uint8_t *data, size_t len, ob_peer_update_t *out) {
    if (OB_UNLIKELY(out == NULL || (data == NULL && len > 0))) {
        return OB_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (OB_UNLIKELY(len > OB_MAX_MESSAGE_BYTES)) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    if (OB_LIKELY(peer_update_decode_canonical_fast(data, len, out))) {
        return OB_OK;
    }
    ob_decode_state_t st;
    ob_decode_state_init(&st);
    size_t tags_cap = 0;
    size_t prefixes_cap = 0;
    size_t neighbors_cap = 0;
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        ob_status_t err = OB_OK;
        size_t tn = ob_varint_decode(data + pos, len - pos, &tag, &err);
        if (tn == 0) {
            ob_peer_update_free(out);
            return err;
        }
        if ((tag >> 4) > OB_MAX_FIELD_NUM) {
            ob_peer_update_free(out);
            return OB_ERR_INVALID_TAG;
        }
        pos += tn;
        uint32_t fnum = (uint32_t)(tag >> 4);
        uint8_t wt = (uint8_t)(tag & 0x0Fu);
        if (fnum == 0) {
            err = ob_validate_field0(data, len, pos, wt, 0, &st, &pos);
            if (err != OB_OK) {
                ob_peer_update_free(out);
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    ob_peer_update_free(out);
                    return err;
                }
                pos += vn;
                out->asn = (uint32_t)v;
            }
            break;
        case 2u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK && !ob_str_assign(&out->router_id, sp, slen)) {
                    err = OB_ERR_OUT_OF_MEMORY;
                }
            }
            break;
        case 3u:
            if (wt == OB_WIRE_BOOL_TRUE || wt == OB_WIRE_BOOL_FALSE) {
                out->active = (wt == OB_WIRE_BOOL_TRUE);
            } else {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            }
            break;
        case 4u:
        case 11u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    ob_peer_update_free(out);
                    return err;
                }
                pos += vn;
                if (fnum == 4u) {
                    out->uptime_sec = v;
                } else {
                    out->sequence = v;
                }
            }
            break;
        case 5u:
            if (wt != OB_WIRE_SINT) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    ob_peer_update_free(out);
                    return err;
                }
                pos += vn;
                out->rssi_dbm = (int32_t)ob_zigzag_decode(v);
            }
            break;
        case 6u:
            if (wt != OB_WIRE_FLOAT64) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                if (len - pos < 8u) {
                    err = OB_ERR_TRUNCATED;
                } else {
                    out->cpu_load = ob_bits_to_f64(ob_read_u64_le(data + pos));
                    pos += 8u;
                }
            }
            break;
        case 7u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    err =
                        decode_str_arr_body(body, blen, &out->tags, &out->tags_len, &tags_cap, &st);
                }
            }
            break;
        case 8u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    err = decode_u32_arr_body(body, blen, &out->prefixes, &out->prefixes_len,
                                              &prefixes_cap, &st);
                }
            }
            break;
        case 9u:
            if (wt != OB_WIRE_SUBMSG) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *sub = NULL;
                size_t slen = 0;
                err = ob_read_len_slice(data, len, pos, 0, &sub, &slen, &pos);
                if (err == OB_OK) {
                    out->has_location = true;
                    err = location_decode_inner(sub, slen, 1u, &st, &out->location);
                }
            }
            break;
        case 10u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    ob_array_hdr_t ah;
                    if (!ob_parse_array_header(body, blen, &ah) || ah.elem_wt != OB_WIRE_SUBMSG) {
                        err = OB_ERR_INVALID_CONTAINER;
                    } else if (!ob_charge_elements(&st, ah.count)) {
                        err = OB_ERR_LIMIT_EXCEEDED;
                    } else if (ah.count > 0) {
                        void *raw_nb = (void *)out->neighbors;
                        if (!ob_grow_heap_array(&raw_nb, &neighbors_cap, out->neighbors_len,
                                                ah.count, sizeof(ob_neighbor_t))) {
                            err = OB_ERR_OUT_OF_MEMORY;
                        } else {
                            out->neighbors = (ob_neighbor_t *)raw_nb;
                            size_t p = ah.body_pos;
                            for (size_t i = 0; i < ah.count; i++) {
                                const uint8_t *sub = NULL;
                                size_t slen = 0;
                                err = ob_read_len_slice(body, blen, p, 0, &sub, &slen, &p);
                                if (err != OB_OK) {
                                    break;
                                }
                                ob_neighbor_t *dst = &out->neighbors[out->neighbors_len++];
                                memset(dst, 0, sizeof(*dst));
                                err = neighbor_decode_inner(sub, slen, 2u, &st, dst);
                                if (err != OB_OK) {
                                    break;
                                }
                            }
                            if (err == OB_OK && p != blen) {
                                err = OB_ERR_TRAILING_BYTES;
                            }
                        }
                    }
                }
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            break;
        }
        if (err != OB_OK) {
            ob_peer_update_free(out);
            return err;
        }
    }
    return OB_OK;
}

static inline size_t location_wire_size(const ob_location_t *loc) {
    size_t sz = 0;
    if (loc->region.len > 0) {
        sz += 1u + ob_varint_size_inline(loc->region.len) + loc->region.len;
    }
    if (loc->datacenter.len > 0) {
        sz += 1u + ob_varint_size_inline(loc->datacenter.len) + loc->datacenter.len;
    }
    if (loc->city.len > 0) {
        sz += 1u + ob_varint_size_inline(loc->city.len) + loc->city.len;
    }
    if (loc->rack != 0) {
        sz += 1u + ob_varint_size_inline(loc->rack);
    }
    if (ob_f32_to_bits(loc->latitude) != 0u) {
        sz += 5u;
    }
    if (ob_f32_to_bits(loc->longitude) != 0u) {
        sz += 5u;
    }
    return sz;
}

static inline uint8_t *location_write_fast(uint8_t *p, const ob_location_t *loc) {
    if (loc->region.len > 0) {
        *p++ = 0x35u;
        p = ob_put_varint_fast(p, loc->region.len);
        memcpy(p, loc->region.data, loc->region.len);
        p += loc->region.len;
    }
    if (loc->datacenter.len > 0) {
        *p++ = 0x55u;
        p = ob_put_varint_fast(p, loc->datacenter.len);
        memcpy(p, loc->datacenter.data, loc->datacenter.len);
        p += loc->datacenter.len;
    }
    if (loc->city.len > 0) {
        *p++ = 0x75u;
        p = ob_put_varint_fast(p, loc->city.len);
        memcpy(p, loc->city.data, loc->city.len);
        p += loc->city.len;
    }
    if (loc->rack != 0) {
        *p++ = 0x81u;
        p = ob_put_varint_fast(p, loc->rack);
    }
    if (ob_f32_to_bits(loc->latitude) != 0u) {
        *p++ = 0xB1u;
        p = ob_put_f32_fast(p, loc->latitude);
    }
    if (ob_f32_to_bits(loc->longitude) != 0u) {
        *p++ = 0xD1u;
        p = ob_put_f32_fast(p, loc->longitude);
    }
    return p;
}

static inline size_t neighbor_wire_size(const ob_neighbor_t *nb) {
    size_t sz = 0;
    if (nb->peer_asn != 0) {
        sz += 1u + ob_varint_size_inline(nb->peer_asn);
    }
    if (nb->router.len > 0) {
        sz += 1u + ob_varint_size_inline(nb->router.len) + nb->router.len;
    }
    if (nb->latency_us != 0) {
        sz += 1u + ob_varint_size_inline(nb->latency_us);
    }
    if (nb->established) {
        sz += 1u;
    }
    return sz;
}

static inline uint8_t *neighbor_write_fast(uint8_t *p, const ob_neighbor_t *nb) {
    if (nb->peer_asn != 0) {
        *p++ = 0x21u;
        p = ob_put_varint_fast(p, nb->peer_asn);
    }
    if (nb->router.len > 0) {
        *p++ = 0x55u;
        p = ob_put_varint_fast(p, nb->router.len);
        memcpy(p, nb->router.data, nb->router.len);
        p += nb->router.len;
    }
    if (nb->latency_us != 0) {
        *p++ = 0x61u;
        p = ob_put_varint_fast(p, nb->latency_us);
    }
    if (nb->established) {
        *p++ = 0x87u;
    }
    return p;
}

ob_status_t ob_location_encode(const ob_location_t *loc, ob_buf_t *out) {
    size_t sz = location_wire_size(loc);
    if (!ob_buf_reserve(out, sz)) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    uint8_t *end = location_write_fast(out->data + out->len, loc);
    out->len = (size_t)(end - out->data);
    return OB_OK;
}

ob_status_t ob_peer_update_encode(const ob_peer_update_t *m, bool self_describing, ob_buf_t *out) {
    if (self_describing) {
        static const ob_f0_field_t kPeerFields[] = {
            {1u, "asn"},      {2u, "router_id"},  {3u, "active"},   {4u, "uptime_sec"},
            {5u, "rssi_dbm"}, {6u, "cpu_load"},   {7u, "tags"},     {8u, "prefixes"},
            {9u, "location"}, {10u, "neighbors"}, {11u, "sequence"}};
        static const ob_f0_field_t kLocFields[] = {{1u, "region"},   {2u, "datacenter"},
                                                   {3u, "city"},     {4u, "rack"},
                                                   {5u, "latitude"}, {6u, "longitude"}};
        static const ob_f0_field_t kNbFields[] = {
            {1u, "peer_asn"}, {2u, "router"}, {3u, "latency_us"}, {4u, "established"}};
        static const ob_f0_child_t kChildren[] = {
            {9u, "Location", kLocFields, 6u},
            {10u, "Neighbor", kNbFields, 4u},
        };
        if (!append_f0_block(out, "PeerUpdate", kPeerFields, 11u, kChildren, 2u)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }

    size_t total = 0;
    uint64_t rssi_zz = 0;
    size_t tags_body_len = 0;
    size_t pref_body_len = 0;
    size_t loc_body_len = 0;
    size_t nb_body_len = 0;

    if (m->asn != 0) {
        total += 1u + ob_varint_size_inline(m->asn);
    }
    if (m->router_id.len > 0) {
        total += 1u + ob_varint_size_inline(m->router_id.len) + m->router_id.len;
    }
    if (m->active) {
        total += 1u;
    }
    if (m->uptime_sec != 0) {
        total += 1u + ob_varint_size_inline(m->uptime_sec);
    }
    if (m->rssi_dbm != 0) {
        rssi_zz = ob_zigzag_encode_inline((int64_t)m->rssi_dbm);
        total += 1u + ob_varint_size_inline(rssi_zz);
    }
    if (ob_f64_to_bits(m->cpu_load) != 0u) {
        total += 9u;
    }
    if (m->tags_len > 0) {
        tags_body_len = 1u + ob_varint_size_inline(m->tags_len);
        for (size_t i = 0; i < m->tags_len; i++) {
            tags_body_len += ob_varint_size_inline(m->tags[i].len) + m->tags[i].len;
        }
        total += 1u + ob_varint_size_inline(tags_body_len) + tags_body_len;
    }
    if (m->prefixes_len > 0) {
        pref_body_len = 1u + ob_varint_size_inline(m->prefixes_len);
        for (size_t i = 0; i < m->prefixes_len; i++) {
            pref_body_len += ob_varint_size_inline(m->prefixes[i]);
        }
        total += 2u + ob_varint_size_inline(pref_body_len) + pref_body_len;
    }
    if (m->has_location) {
        loc_body_len = location_wire_size(&m->location);
        total += 2u + ob_varint_size_inline(loc_body_len) + loc_body_len;
    }
    size_t nb_sizes_stack[64];
    size_t *nb_sizes = nb_sizes_stack;
    if (m->neighbors_len > 0) {
        nb_body_len = 1u + ob_varint_size_inline(m->neighbors_len);
        for (size_t i = 0; i < m->neighbors_len; i++) {
            size_t nsz = neighbor_wire_size(&m->neighbors[i]);
            if (i < 64u) {
                nb_sizes[i] = nsz;
            }
            nb_body_len += ob_varint_size_inline(nsz) + nsz;
        }
        total += 2u + ob_varint_size_inline(nb_body_len) + nb_body_len;
    }
    if (m->sequence != 0) {
        total += 2u + ob_varint_size_inline(m->sequence);
    }

    if (OB_UNLIKELY(!ob_buf_ensure_fast(out, total))) {
        return OB_ERR_OUT_OF_MEMORY;
    }

    uint8_t *p = out->data + out->len;
    if (m->asn != 0) {
        *p++ = 0x21u;
        p = ob_put_varint_fast(p, m->asn);
    }
    if (m->router_id.len > 0) {
        *p++ = 0x55u;
        p = ob_put_varint_fast(p, m->router_id.len);
        memcpy(p, m->router_id.data, m->router_id.len);
        p += m->router_id.len;
    }
    if (m->active) {
        *p++ = 0x67u;
    }
    if (m->uptime_sec != 0) {
        *p++ = 0x81u;
        p = ob_put_varint_fast(p, m->uptime_sec);
    }
    if (m->rssi_dbm != 0) {
        *p++ = 0xA3u;
        p = ob_put_varint_fast(p, rssi_zz);
    }
    if (ob_f64_to_bits(m->cpu_load) != 0u) {
        *p++ = 0xD3u;
        p = ob_put_f64_fast(p, m->cpu_load);
    }
    if (m->tags_len > 0) {
        *p++ = 0xFBu;
        p = ob_put_varint_fast(p, tags_body_len);
        *p++ = OB_WIRE_STRING;
        p = ob_put_varint_fast(p, m->tags_len);
        for (size_t i = 0; i < m->tags_len; i++) {
            size_t slen = m->tags[i].len;
            p = ob_put_varint_fast(p, slen);
            if (slen > 0) {
                memcpy(p, m->tags[i].data, slen);
                p += slen;
            }
        }
    }
    if (m->prefixes_len > 0) {
        *p++ = 0x36u;
        *p++ = 0x02u;
        p = ob_put_varint_fast(p, pref_body_len);
        *p++ = OB_WIRE_UINT;
        p = ob_put_varint_fast(p, m->prefixes_len);
        size_t i = 0;
        while (i < m->prefixes_len) {
            if (m->prefixes_len - i >= 4u && m->prefixes[i] <= 127u) {
                size_t k = ob_encode_1b_varints_u32_simd(m->prefixes + i, m->prefixes_len - i, p);
                if (k > 0) {
                    p += k;
                    i += k;
                    continue;
                }
            }
            p = ob_put_varint_fast(p, m->prefixes[i++]);
        }
    }
    if (m->has_location) {
        *p++ = 0x72u;
        *p++ = 0x02u;
        p = ob_put_varint_fast(p, loc_body_len);
        p = location_write_fast(p, &m->location);
    }
    if (m->neighbors_len > 0) {
        *p++ = 0xB6u;
        *p++ = 0x02u;
        p = ob_put_varint_fast(p, nb_body_len);
        *p++ = OB_WIRE_SUBMSG;
        p = ob_put_varint_fast(p, m->neighbors_len);
        for (size_t i = 0; i < m->neighbors_len; i++) {
            size_t nsz = (i < 64u) ? nb_sizes[i] : neighbor_wire_size(&m->neighbors[i]);
            p = ob_put_varint_fast(p, nsz);
            p = neighbor_write_fast(p, &m->neighbors[i]);
        }
    }
    if (m->sequence != 0) {
        *p++ = 0xC2u;
        *p++ = 0x02u;
        p = ob_put_varint_fast(p, m->sequence);
    }
    out->len = (size_t)(p - out->data);
    return OB_OK;
}

/* =========================================================================
 * Zero-Copy Borrowed PeerUpdate View Decoder (Single-Pass Canonical + Arena)
 * ========================================================================= */

static inline bool location_decode_view_fast(const uint8_t *data, size_t len,
                                             ob_location_view_t *out) {
    const uint8_t *p = data;
    const uint8_t *end = data + len;

    if (p < end && *p == 0x35u) {
        p++;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        if (OB_UNLIKELY(!ob_is_ascii_simd(p, (size_t)slen))) {
            return false;
        }
        out->region.data = (const char *)p;
        out->region.len = (size_t)slen;
        p += (size_t)slen;
    } else {
        out->region.data = NULL;
        out->region.len = 0;
    }
    if (p < end && *p == 0x55u) {
        p++;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        if (OB_UNLIKELY(!ob_is_ascii_simd(p, (size_t)slen))) {
            return false;
        }
        out->datacenter.data = (const char *)p;
        out->datacenter.len = (size_t)slen;
        p += (size_t)slen;
    } else {
        out->datacenter.data = NULL;
        out->datacenter.len = 0;
    }
    if (p < end && *p == 0x75u) {
        p++;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        if (OB_UNLIKELY(!ob_is_ascii_simd(p, (size_t)slen))) {
            return false;
        }
        out->city.data = (const char *)p;
        out->city.len = (size_t)slen;
        p += (size_t)slen;
    } else {
        out->city.data = NULL;
        out->city.len = 0;
    }
    if (p < end && *p == 0x81u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        out->rack = (uint32_t)v;
        p += vn;
    } else {
        out->rack = 0;
    }
    if (p < end && *p == 0xB1u) {
        if (OB_UNLIKELY((size_t)(end - p) < 5u)) {
            return false;
        }
        out->latitude = ob_bits_to_f32(ob_load_u32_unaligned(p + 1u));
        p += 5u;
    } else {
        out->latitude = 0.0f;
    }
    if (p < end && *p == 0xD1u) {
        if (OB_UNLIKELY((size_t)(end - p) < 5u)) {
            return false;
        }
        out->longitude = ob_bits_to_f32(ob_load_u32_unaligned(p + 1u));
        p += 5u;
    } else {
        out->longitude = 0.0f;
    }
    return p == end;
}

static inline bool neighbor_decode_view_fast(const uint8_t *data, size_t len,
                                             ob_neighbor_view_t *out) {
    const uint8_t *p = data;
    const uint8_t *end = data + len;

    if (p < end && *p == 0x21u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        out->peer_asn = (uint32_t)v;
        p += vn;
    } else {
        out->peer_asn = 0;
    }
    if (p < end && *p == 0x55u) {
        p++;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        if (OB_UNLIKELY(!ob_is_ascii_simd(p, (size_t)slen))) {
            return false;
        }
        out->router.data = (const char *)p;
        out->router.len = (size_t)slen;
        p += (size_t)slen;
    } else {
        out->router.data = NULL;
        out->router.len = 0;
    }
    if (p < end && *p == 0x61u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        out->latency_us = (uint32_t)v;
        p += vn;
    } else {
        out->latency_us = 0;
    }
    if (p < end && (*p & 0xFDu) == 0x85u) {
        out->established = ((*p & 0x02u) != 0u);
        p++;
    } else {
        out->established = false;
    }
    return p == end;
}

static bool peer_update_decode_view_canonical(const uint8_t *data, size_t len, ob_arena_t *arena,
                                              ob_peer_update_view_t *out) {
    const uint8_t *p = data;
    const uint8_t *end = data + len;

    /* Field 1: asn (0x21) */
    if (p < end && *p == 0x21u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        out->asn = (uint32_t)v;
        p += vn;
    } else {
        out->asn = 0;
    }
    /* Field 2: router_id (0x55) */
    if (p < end && *p == 0x55u) {
        p++;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        if (OB_UNLIKELY(!ob_is_ascii_simd(p, (size_t)slen))) {
            return false;
        }
        out->router_id.data = (const char *)p;
        out->router_id.len = (size_t)slen;
        p += (size_t)slen;
    } else {
        out->router_id.data = NULL;
        out->router_id.len = 0;
    }
    /* Field 3: active (0x65 / 0x67) */
    if (p < end && (*p & 0xFDu) == 0x65u) {
        out->active = ((*p & 0x02u) != 0u);
        p++;
    } else {
        out->active = false;
    }
    /* Field 4: uptime_sec (0x81) */
    if (p < end && *p == 0x81u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        out->uptime_sec = v;
        p += vn;
    } else {
        out->uptime_sec = 0;
    }
    /* Field 5: rssi_dbm (0xA3) */
    if (p < end && *p == 0xA3u) {
        p++;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        out->rssi_dbm = (int32_t)ob_zigzag_decode_inline(v);
        p += vn;
    } else {
        out->rssi_dbm = 0;
    }
    /* Field 6: cpu_load (0xD3) */
    if (p < end && *p == 0xD3u) {
        if (OB_UNLIKELY((size_t)(end - p) < 9u)) {
            return false;
        }
        out->cpu_load = ob_bits_to_f64(ob_load_u64_unaligned(p + 1u));
        p += 9u;
    } else {
        out->cpu_load = 0.0;
    }
    /* Field 7: tags (0xFB = WireArray(WireString)) */
    size_t total_elems = 0;
    if (p < end && *p == 0xFBu) {
        p++;
        uint64_t alen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &alen);
        if (OB_UNLIKELY(vn == 0 || alen < 2u || alen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        const uint8_t *abody = p;
        const uint8_t *aend = p + (size_t)alen;
        if (OB_UNLIKELY(abody[0] != OB_WIRE_STRING)) {
            return false;
        }
        uint64_t cnt = 0;
        size_t cn = ob_varint_decode_fast(abody + 1u, (size_t)(aend - abody - 1u), &cnt);
        const uint8_t *tp = abody + 1u + cn;
        if (OB_UNLIKELY(cn == 0 || cnt > (uint64_t)(aend - tp) || (cnt == 0 && tp != aend))) {
            return false;
        }
        if (OB_UNLIKELY(cnt > OB_MAX_TOTAL_ELEMENTS ||
                        total_elems > OB_MAX_TOTAL_ELEMENTS - (size_t)cnt)) {
            return false;
        }
        total_elems += (size_t)cnt;
        if (cnt > 0) {
            if (OB_UNLIKELY(!ob_is_ascii_simd(tp, (size_t)(aend - tp)))) {
                return false;
            }
            ob_str_view_t *arr = (ob_str_view_t *)ob_arena_alloc_fast(
                arena, (size_t)cnt * sizeof(ob_str_view_t), 8u);
            if (OB_UNLIKELY(arr == NULL)) {
                return false;
            }
            for (size_t i = 0; i < (size_t)cnt; i++) {
                uint64_t slen = 0;
                size_t sn = ob_varint_decode_fast(tp, (size_t)(aend - tp), &slen);
                if (OB_UNLIKELY(sn == 0 || slen > (uint64_t)(aend - tp - sn))) {
                    return false;
                }
                tp += sn;
                arr[i].data = (const char *)tp;
                arr[i].len = (size_t)slen;
                tp += (size_t)slen;
            }
            if (OB_UNLIKELY(tp != aend)) {
                return false;
            }
            out->tags = arr;
            out->tags_len = (size_t)cnt;
        } else {
            out->tags = NULL;
            out->tags_len = 0;
        }
        p = aend;
    } else {
        out->tags = NULL;
        out->tags_len = 0;
    }
    /* Field 8: prefixes ({0x36, 0x02} = WireArray(WireUint)) */
    if ((size_t)(end - p) >= 2u && p[0] == 0x36u && p[1] == 0x02u) {
        p += 2u;
        uint64_t alen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &alen);
        if (OB_UNLIKELY(vn == 0 || alen < 2u || alen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        const uint8_t *abody = p;
        const uint8_t *aend = p + (size_t)alen;
        if (OB_UNLIKELY(abody[0] != OB_WIRE_UINT)) {
            return false;
        }
        uint64_t cnt = 0;
        size_t cn = ob_varint_decode_fast(abody + 1u, (size_t)(aend - abody - 1u), &cnt);
        const uint8_t *pp = abody + 1u + cn;
        if (OB_UNLIKELY(cn == 0 || cnt > (uint64_t)(aend - pp) || (cnt == 0 && pp != aend))) {
            return false;
        }
        if (OB_UNLIKELY(cnt > OB_MAX_TOTAL_ELEMENTS ||
                        total_elems > OB_MAX_TOTAL_ELEMENTS - (size_t)cnt)) {
            return false;
        }
        total_elems += (size_t)cnt;
        if (cnt > 0) {
            uint32_t *arr =
                (uint32_t *)ob_arena_alloc_fast(arena, (size_t)cnt * sizeof(uint32_t), 4u);
            if (OB_UNLIKELY(arr == NULL)) {
                return false;
            }
            size_t i = 0;
            if ((size_t)cnt >= 4u && (*pp & 1u) != 0u) {
                size_t lim = (size_t)cnt < (size_t)(aend - pp) ? (size_t)cnt : (size_t)(aend - pp);
                size_t k = ob_decode_1b_varints_u32_simd(pp, arr, lim);
                pp += k;
                i = k;
            }
            while (i < (size_t)cnt) {
                uint64_t v = 0;
                size_t sn = ob_varint_decode_fast(pp, (size_t)(aend - pp), &v);
                if (OB_UNLIKELY(sn == 0)) {
                    return false;
                }
                pp += sn;
                arr[i++] = (uint32_t)v;
            }
            if (OB_UNLIKELY(pp != aend)) {
                return false;
            }
            out->prefixes = arr;
            out->prefixes_len = (size_t)cnt;
        } else {
            out->prefixes = NULL;
            out->prefixes_len = 0;
        }
        p = aend;
    } else {
        out->prefixes = NULL;
        out->prefixes_len = 0;
    }
    /* Field 9: location ({0x72, 0x02} = WireSubMsg) */
    if ((size_t)(end - p) >= 2u && p[0] == 0x72u && p[1] == 0x02u) {
        p += 2u;
        uint64_t slen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &slen);
        if (OB_UNLIKELY(vn == 0 || slen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        out->has_location = true;
        if (OB_UNLIKELY(!location_decode_view_fast(p, (size_t)slen, &out->location))) {
            return false;
        }
        p += (size_t)slen;
    } else {
        out->has_location = false;
        memset(&out->location, 0, sizeof(out->location));
    }
    /* Field 10: neighbors ({0xB6, 0x02} = WireArray(WireSubMsg)) */
    if ((size_t)(end - p) >= 2u && p[0] == 0xB6u && p[1] == 0x02u) {
        p += 2u;
        uint64_t alen = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &alen);
        if (OB_UNLIKELY(vn == 0 || alen < 2u || alen > (uint64_t)(end - p - vn))) {
            return false;
        }
        p += vn;
        const uint8_t *abody = p;
        const uint8_t *aend = p + (size_t)alen;
        if (OB_UNLIKELY(abody[0] != OB_WIRE_SUBMSG)) {
            return false;
        }
        uint64_t cnt = 0;
        size_t cn = ob_varint_decode_fast(abody + 1u, (size_t)(aend - abody - 1u), &cnt);
        const uint8_t *np = abody + 1u + cn;
        if (OB_UNLIKELY(cn == 0 || cnt > (uint64_t)(aend - np) || (cnt == 0 && np != aend))) {
            return false;
        }
        if (OB_UNLIKELY(cnt > OB_MAX_TOTAL_ELEMENTS ||
                        total_elems > OB_MAX_TOTAL_ELEMENTS - (size_t)cnt)) {
            return false;
        }
        total_elems += (size_t)cnt;
        if (cnt > 0) {
            ob_neighbor_view_t *arr = (ob_neighbor_view_t *)ob_arena_alloc_fast(
                arena, (size_t)cnt * sizeof(ob_neighbor_view_t), 8u);
            if (OB_UNLIKELY(arr == NULL)) {
                return false;
            }
            for (size_t i = 0; i < (size_t)cnt; i++) {
                uint64_t slen = 0;
                size_t sn = ob_varint_decode_fast(np, (size_t)(aend - np), &slen);
                if (OB_UNLIKELY(sn == 0 || slen > (uint64_t)(aend - np - sn))) {
                    return false;
                }
                np += sn;
                if (OB_UNLIKELY(!neighbor_decode_view_fast(np, (size_t)slen, &arr[i]))) {
                    return false;
                }
                np += (size_t)slen;
            }
            if (OB_UNLIKELY(np != aend)) {
                return false;
            }
            out->neighbors = arr;
            out->neighbors_len = (size_t)cnt;
        } else {
            out->neighbors = NULL;
            out->neighbors_len = 0;
        }
        p = aend;
    } else {
        out->neighbors = NULL;
        out->neighbors_len = 0;
    }
    /* Field 11: sequence ({0xC2, 0x02} = WireUint) */
    if ((size_t)(end - p) >= 2u && p[0] == 0xC2u && p[1] == 0x02u) {
        p += 2u;
        uint64_t v = 0;
        size_t vn = ob_varint_decode_fast(p, (size_t)(end - p), &v);
        if (OB_UNLIKELY(vn == 0)) {
            return false;
        }
        out->sequence = v;
        p += vn;
    } else {
        out->sequence = 0;
    }
    return p == end;
}

static ob_status_t location_decode_view_general(const uint8_t *data, size_t len, uint32_t depth,
                                                ob_decode_state_t *st, ob_location_view_t *out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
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
            err = ob_validate_field0(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
        case 2u:
        case 3u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK) {
                    ob_str_view_t *dst = (fnum == 1u)   ? &out->region
                                         : (fnum == 2u) ? &out->datacenter
                                                        : &out->city;
                    dst->data = (const char *)sp;
                    dst->len = slen;
                }
            }
            break;
        case 4u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->rack = (uint32_t)v;
            }
            break;
        case 5u:
        case 6u:
            if (wt != OB_WIRE_FLOAT32) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else if (len - pos < 4u) {
                return OB_ERR_TRUNCATED;
            } else {
                float f = ob_bits_to_f32(ob_read_u32_le(data + pos));
                pos += 4u;
                if (fnum == 5u) {
                    out->latitude = f;
                } else {
                    out->longitude = f;
                }
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            break;
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}

static ob_status_t neighbor_decode_view_general(const uint8_t *data, size_t len, uint32_t depth,
                                                ob_decode_state_t *st, ob_neighbor_view_t *out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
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
            err = ob_validate_field0(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
        case 3u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                if (fnum == 1u) {
                    out->peer_asn = (uint32_t)v;
                } else {
                    out->latency_us = (uint32_t)v;
                }
            }
            break;
        case 2u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK) {
                    out->router.data = (const char *)sp;
                    out->router.len = slen;
                }
            }
            break;
        case 4u:
            if (wt == OB_WIRE_BOOL_TRUE || wt == OB_WIRE_BOOL_FALSE) {
                out->established = (wt == OB_WIRE_BOOL_TRUE);
            } else {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            break;
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}

ob_status_t ob_peer_update_decode_view(const uint8_t *data, size_t len, ob_arena_t *arena,
                                       ob_peer_update_view_t *out) {
    if (OB_UNLIKELY(arena == NULL || out == NULL || (data == NULL && len > 0))) {
        return OB_ERR_INVALID_ARG;
    }
    if (OB_UNLIKELY(len > OB_MAX_MESSAGE_BYTES)) {
        memset(out, 0, sizeof(*out));
        return OB_ERR_LIMIT_EXCEEDED;
    }
    size_t saved_pos = arena->pos;
    size_t saved_ov = arena->overflow_len;
    size_t saved_ov_bytes = arena->overflow_bytes;
    if (OB_LIKELY(peer_update_decode_view_canonical(data, len, arena, out))) {
        return OB_OK;
    }

    /* Fallback to general tag-switch view decoder (handles out-of-order, Field #0, non-ASCII). */
    arena->pos = saved_pos;
    for (size_t i = saved_ov; i < arena->overflow_len; i++) {
        free(arena->overflow[i]);
    }
    arena->overflow_len = saved_ov;
    arena->overflow_bytes = saved_ov_bytes;
    memset(out, 0, sizeof(*out));
    ob_decode_state_t st;
    ob_decode_state_init(&st);
    size_t tags_cap = 0;
    size_t prefixes_cap = 0;
    size_t neighbors_cap = 0;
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
            err = ob_validate_field0(data, len, pos, wt, 0, &st, &pos);
            if (err != OB_OK) {
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->asn = (uint32_t)v;
            }
            break;
        case 2u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK) {
                    out->router_id.data = (const char *)sp;
                    out->router_id.len = slen;
                }
            }
            break;
        case 3u:
            if (wt == OB_WIRE_BOOL_TRUE || wt == OB_WIRE_BOOL_FALSE) {
                out->active = (wt == OB_WIRE_BOOL_TRUE);
            } else {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            }
            break;
        case 4u:
        case 11u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                if (fnum == 4u) {
                    out->uptime_sec = v;
                } else {
                    out->sequence = v;
                }
            }
            break;
        case 5u:
            if (wt != OB_WIRE_SINT) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->rssi_dbm = (int32_t)ob_zigzag_decode(v);
            }
            break;
        case 6u:
            if (wt != OB_WIRE_FLOAT64) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else if (len - pos < 8u) {
                err = OB_ERR_TRUNCATED;
            } else {
                out->cpu_load = ob_bits_to_f64(ob_read_u64_le(data + pos));
                pos += 8u;
            }
            break;
        case 7u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    ob_array_hdr_t ah;
                    if (!ob_parse_array_header(body, blen, &ah) || ah.elem_wt != OB_WIRE_STRING) {
                        err = OB_ERR_INVALID_CONTAINER;
                    } else if (!ob_charge_elements(&st, ah.count)) {
                        err = OB_ERR_LIMIT_EXCEEDED;
                    } else if (ah.count > 0) {
                        void *raw_tags = (void *)out->tags;
                        if (!ob_grow_arena_array(arena, &raw_tags, &tags_cap, out->tags_len,
                                                 ah.count, sizeof(ob_str_view_t), 8u)) {
                            return OB_ERR_OUT_OF_MEMORY;
                        }
                        out->tags = (ob_str_view_t *)raw_tags;
                        size_t p = ah.body_pos;
                        for (size_t i = 0; i < ah.count; i++) {
                            const uint8_t *sp = NULL;
                            size_t slen = 0;
                            err = ob_read_str_slice(body, blen, p, &sp, &slen, &p);
                            if (err != OB_OK) {
                                break;
                            }
                            out->tags[out->tags_len].data = (const char *)sp;
                            out->tags[out->tags_len].len = slen;
                            out->tags_len++;
                        }
                        if (err == OB_OK && p != blen) {
                            err = OB_ERR_TRAILING_BYTES;
                        }
                    }
                }
            }
            break;
        case 8u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    ob_array_hdr_t ah;
                    if (!ob_parse_array_header(body, blen, &ah) || ah.elem_wt != OB_WIRE_UINT) {
                        err = OB_ERR_INVALID_CONTAINER;
                    } else if (!ob_charge_elements(&st, ah.count)) {
                        err = OB_ERR_LIMIT_EXCEEDED;
                    } else if (ah.count > 0) {
                        void *raw_pref = (void *)out->prefixes;
                        if (!ob_grow_arena_array(arena, &raw_pref, &prefixes_cap, out->prefixes_len,
                                                 ah.count, sizeof(uint32_t), 4u)) {
                            return OB_ERR_OUT_OF_MEMORY;
                        }
                        out->prefixes = (uint32_t *)raw_pref;
                        size_t p = ah.body_pos;
                        for (size_t i = 0; i < ah.count; i++) {
                            uint64_t v = 0;
                            size_t vn = ob_varint_decode(body + p, blen - p, &v, &err);
                            if (vn == 0) {
                                break;
                            }
                            p += vn;
                            out->prefixes[out->prefixes_len++] = (uint32_t)v;
                        }
                        if (err == OB_OK && p != blen) {
                            err = OB_ERR_TRAILING_BYTES;
                        }
                    }
                }
            }
            break;
        case 9u:
            if (wt != OB_WIRE_SUBMSG) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *sub = NULL;
                size_t slen = 0;
                err = ob_read_len_slice(data, len, pos, 0, &sub, &slen, &pos);
                if (err == OB_OK) {
                    out->has_location = true;
                    err = location_decode_view_general(sub, slen, 1u, &st, &out->location);
                }
            }
            break;
        case 10u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    ob_array_hdr_t ah;
                    if (!ob_parse_array_header(body, blen, &ah) || ah.elem_wt != OB_WIRE_SUBMSG) {
                        err = OB_ERR_INVALID_CONTAINER;
                    } else if (!ob_charge_elements(&st, ah.count)) {
                        err = OB_ERR_LIMIT_EXCEEDED;
                    } else if (ah.count > 0) {
                        void *raw_nb = (void *)out->neighbors;
                        if (!ob_grow_arena_array(arena, &raw_nb, &neighbors_cap, out->neighbors_len,
                                                 ah.count, sizeof(ob_neighbor_view_t), 8u)) {
                            return OB_ERR_OUT_OF_MEMORY;
                        }
                        out->neighbors = (ob_neighbor_view_t *)raw_nb;
                        size_t p = ah.body_pos;
                        for (size_t i = 0; i < ah.count; i++) {
                            const uint8_t *sub = NULL;
                            size_t slen = 0;
                            err = ob_read_len_slice(body, blen, p, 0, &sub, &slen, &p);
                            if (err != OB_OK) {
                                break;
                            }
                            ob_neighbor_view_t *dst = &out->neighbors[out->neighbors_len++];
                            memset(dst, 0, sizeof(*dst));
                            err = neighbor_decode_view_general(sub, slen, 2u, &st, dst);
                            if (err != OB_OK) {
                                break;
                            }
                        }
                        if (err == OB_OK && p != blen) {
                            err = OB_ERR_TRAILING_BYTES;
                        }
                    }
                }
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            break;
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}

/* =========================================================================
 * TestAllTypes / AllTypesSubMsg
 * ========================================================================= */

static void all_types_submsg_free(ob_all_types_submsg_t *s) {
    ob_str_free(&s->label);
    s->id = 0;
    s->flag = false;
    s->score = 0;
}

void ob_test_all_types_free(ob_test_all_types_t *m) {
    if (m == NULL) {
        return;
    }
    ob_str_free(&m->f6_string);
    ob_bytes_free(&m->f7_bytes);
    all_types_submsg_free(&m->f8_sub_msg);
    for (size_t i = 0; i < m->f9_string_arr_len; i++) {
        ob_str_free(&m->f9_string_arr[i]);
    }
    free(m->f9_string_arr);
    free(m->f10_uint32_arr);
    for (size_t i = 0; i < m->f11_sub_msg_arr_len; i++) {
        all_types_submsg_free(&m->f11_sub_msg_arr[i]);
    }
    free(m->f11_sub_msg_arr);
    ob_map_str_u64_free(&m->f12_map_str_uint);
    ob_str_free(&m->f20_overflow_str);
    memset(m, 0, sizeof(*m));
}

static ob_status_t all_types_submsg_decode(const uint8_t *data, size_t len, uint32_t depth,
                                           ob_decode_state_t *st, ob_all_types_submsg_t *out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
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
            err = ob_validate_field0(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->id = (uint32_t)v;
            }
            break;
        case 2u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK && !ob_str_assign(&out->label, sp, slen)) {
                    return OB_ERR_OUT_OF_MEMORY;
                }
            }
            break;
        case 3u:
            if (wt == OB_WIRE_BOOL_TRUE || wt == OB_WIRE_BOOL_FALSE) {
                out->flag = (wt == OB_WIRE_BOOL_TRUE);
            } else {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            }
            break;
        case 4u:
            if (wt != OB_WIRE_SINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->score = ob_zigzag_decode(v);
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            break;
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}

static ob_status_t all_types_submsg_encode(const ob_all_types_submsg_t *s, ob_buf_t *out) {
    if (s->id != 0 &&
        (!ob_buf_append_tag(out, 1u, OB_WIRE_UINT) || !ob_buf_append_varint(out, s->id))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (s->label.len > 0 && (!ob_buf_append_tag(out, 2u, OB_WIRE_STRING) ||
                             !ob_buf_append_string_payload(out, s->label.data, s->label.len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (s->flag && !ob_buf_append_tag(out, 3u, OB_WIRE_BOOL_TRUE)) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (s->score != 0 && (!ob_buf_append_tag(out, 4u, OB_WIRE_SINT) ||
                          !ob_buf_append_varint(out, ob_zigzag_encode(s->score)))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    return OB_OK;
}

ob_status_t ob_test_all_types_decode(const uint8_t *data, size_t len, ob_test_all_types_t *out) {
    if (OB_UNLIKELY(out == NULL || (data == NULL && len > 0))) {
        return OB_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (OB_UNLIKELY(len > OB_MAX_MESSAGE_BYTES)) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    ob_decode_state_t st;
    ob_decode_state_init(&st);
    size_t f9_cap = 0;
    size_t f10_cap = 0;
    size_t f11_cap = 0;
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        ob_status_t err = OB_OK;
        size_t tn = ob_varint_decode(data + pos, len - pos, &tag, &err);
        if (tn == 0) {
            ob_test_all_types_free(out);
            return err;
        }
        if ((tag >> 4) > OB_MAX_FIELD_NUM) {
            ob_test_all_types_free(out);
            return OB_ERR_INVALID_TAG;
        }
        pos += tn;
        uint32_t fnum = (uint32_t)(tag >> 4);
        uint8_t wt = (uint8_t)(tag & 0x0Fu);
        if (fnum == 0) {
            err = ob_validate_field0(data, len, pos, wt, 0, &st, &pos);
            if (err != OB_OK) {
                ob_test_all_types_free(out);
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
        case 2u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    ob_test_all_types_free(out);
                    return err;
                }
                pos += vn;
                if (fnum == 1u) {
                    out->f1_uint32 = (uint32_t)v;
                } else {
                    out->f2_uint64 = v;
                }
            }
            break;
        case 3u:
        case 4u:
            if (wt != OB_WIRE_SINT) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    ob_test_all_types_free(out);
                    return err;
                }
                pos += vn;
                if (fnum == 3u) {
                    out->f3_sint32 = (int32_t)ob_zigzag_decode(v);
                } else {
                    out->f4_sint64 = ob_zigzag_decode(v);
                }
            }
            break;
        case 5u:
            if (wt == OB_WIRE_BOOL_TRUE || wt == OB_WIRE_BOOL_FALSE) {
                out->f5_bool = (wt == OB_WIRE_BOOL_TRUE);
            } else {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            }
            break;
        case 6u:
        case 20u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK) {
                    ob_str_t *dst = (fnum == 6u) ? &out->f6_string : &out->f20_overflow_str;
                    if (!ob_str_assign(dst, sp, slen)) {
                        err = OB_ERR_OUT_OF_MEMORY;
                    }
                }
            }
            break;
        case 7u:
            if (wt != OB_WIRE_BYTES) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *bp = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 0, &bp, &blen, &pos);
                if (err == OB_OK && !ob_bytes_assign(&out->f7_bytes, bp, blen)) {
                    err = OB_ERR_OUT_OF_MEMORY;
                }
            }
            break;
        case 8u:
            if (wt != OB_WIRE_SUBMSG) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *sub = NULL;
                size_t slen = 0;
                err = ob_read_len_slice(data, len, pos, 0, &sub, &slen, &pos);
                if (err == OB_OK) {
                    out->has_f8_sub_msg = true;
                    err = all_types_submsg_decode(sub, slen, 1u, &st, &out->f8_sub_msg);
                }
            }
            break;
        case 9u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    err = decode_str_arr_body(body, blen, &out->f9_string_arr,
                                              &out->f9_string_arr_len, &f9_cap, &st);
                }
            }
            break;
        case 10u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    err = decode_u32_arr_body(body, blen, &out->f10_uint32_arr,
                                              &out->f10_uint32_arr_len, &f10_cap, &st);
                }
            }
            break;
        case 11u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    ob_array_hdr_t ah;
                    if (!ob_parse_array_header(body, blen, &ah) || ah.elem_wt != OB_WIRE_SUBMSG) {
                        err = OB_ERR_INVALID_CONTAINER;
                    } else if (!ob_charge_elements(&st, ah.count)) {
                        err = OB_ERR_LIMIT_EXCEEDED;
                    } else if (ah.count > 0) {
                        void *raw_arr = (void *)out->f11_sub_msg_arr;
                        if (!ob_grow_heap_array(&raw_arr, &f11_cap, out->f11_sub_msg_arr_len,
                                                ah.count, sizeof(ob_all_types_submsg_t))) {
                            err = OB_ERR_OUT_OF_MEMORY;
                        } else {
                            out->f11_sub_msg_arr = (ob_all_types_submsg_t *)raw_arr;
                            size_t p = ah.body_pos;
                            for (size_t i = 0; i < ah.count; i++) {
                                const uint8_t *sub = NULL;
                                size_t slen = 0;
                                err = ob_read_len_slice(body, blen, p, 0, &sub, &slen, &p);
                                if (err != OB_OK) {
                                    break;
                                }
                                ob_all_types_submsg_t *dst =
                                    &out->f11_sub_msg_arr[out->f11_sub_msg_arr_len++];
                                memset(dst, 0, sizeof(*dst));
                                err = all_types_submsg_decode(sub, slen, 2u, &st, dst);
                                if (err != OB_OK) {
                                    break;
                                }
                            }
                            if (err == OB_OK && p != blen) {
                                err = OB_ERR_TRAILING_BYTES;
                            }
                        }
                    }
                }
            }
            break;
        case 12u:
            if (wt != OB_WIRE_MAP) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 3u, &body, &blen, &pos);
                if (err == OB_OK) {
                    err = decode_map_str_u64_body(body, blen, &out->f12_map_str_uint, &st);
                }
            }
            break;
        case 13u:
            if (wt != OB_WIRE_FLOAT32) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else if (len - pos < 4u) {
                err = OB_ERR_TRUNCATED;
            } else {
                out->f13_float32 = ob_bits_to_f32(ob_read_u32_le(data + pos));
                pos += 4u;
            }
            break;
        case 14u:
            if (wt != OB_WIRE_FLOAT64) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else if (len - pos < 8u) {
                err = OB_ERR_TRUNCATED;
            } else {
                out->f14_float64 = ob_bits_to_f64(ob_read_u64_le(data + pos));
                pos += 8u;
            }
            break;
        case 15u:
            if (wt != OB_WIRE_FIXED32) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else if (len - pos < 4u) {
                err = OB_ERR_TRUNCATED;
            } else {
                out->f15_fixed32 = ob_read_u32_le(data + pos);
                pos += 4u;
            }
            break;
        case 16u:
            if (wt != OB_WIRE_FIXED64) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else if (len - pos < 8u) {
                err = OB_ERR_TRUNCATED;
            } else {
                out->f16_fixed64 = ob_read_u64_le(data + pos);
                pos += 8u;
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            break;
        }
        if (err != OB_OK) {
            ob_test_all_types_free(out);
            return err;
        }
    }
    return OB_OK;
}

ob_status_t ob_test_all_types_encode(const ob_test_all_types_t *m, bool self_describing,
                                     ob_buf_t *out) {
    if (self_describing) {
        static const ob_f0_field_t kFields[] = {
            {1u, "f1_uint32"},       {2u, "f2_uint64"},        {3u, "f3_sint32"},
            {4u, "f4_sint64"},       {5u, "f5_bool"},          {6u, "f6_string"},
            {7u, "f7_bytes"},        {8u, "f8_sub_msg"},       {9u, "f9_string_arr"},
            {10u, "f10_uint32_arr"}, {11u, "f11_sub_msg_arr"}, {12u, "f12_map_str_uint"},
            {13u, "f13_float32"},    {14u, "f14_float64"},     {15u, "f15_fixed32"},
            {16u, "f16_fixed64"},    {20u, "f20_overflow_str"}};
        static const ob_f0_field_t kSubFields[] = {
            {1u, "id"}, {2u, "label"}, {3u, "flag"}, {4u, "score"}};
        static const ob_f0_child_t kChildren[] = {
            {8u, "AllTypesSubMsg", kSubFields, 4u},
            {11u, "AllTypesSubMsg", kSubFields, 4u},
        };
        if (!append_f0_block(out, "TestAllTypes", kFields, 17u, kChildren, 2u)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }

    if (m->f1_uint32 != 0 &&
        (!ob_buf_append_tag(out, 1u, OB_WIRE_UINT) || !ob_buf_append_varint(out, m->f1_uint32))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->f2_uint64 != 0 &&
        (!ob_buf_append_tag(out, 2u, OB_WIRE_UINT) || !ob_buf_append_varint(out, m->f2_uint64))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->f3_sint32 != 0 &&
        (!ob_buf_append_tag(out, 3u, OB_WIRE_SINT) ||
         !ob_buf_append_varint(out, ob_zigzag_encode((int64_t)m->f3_sint32)))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->f4_sint64 != 0 && (!ob_buf_append_tag(out, 4u, OB_WIRE_SINT) ||
                              !ob_buf_append_varint(out, ob_zigzag_encode(m->f4_sint64)))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->f5_bool && !ob_buf_append_tag(out, 5u, OB_WIRE_BOOL_TRUE)) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->f6_string.len > 0 &&
        (!ob_buf_append_tag(out, 6u, OB_WIRE_STRING) ||
         !ob_buf_append_string_payload(out, m->f6_string.data, m->f6_string.len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->f7_bytes.len > 0 &&
        (!ob_buf_append_tag(out, 7u, OB_WIRE_BYTES) ||
         !ob_buf_append_bytes_payload(out, m->f7_bytes.data, m->f7_bytes.len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->has_f8_sub_msg) {
        if (!ob_buf_append_tag(out, 8u, OB_WIRE_SUBMSG)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        ob_status_t err = all_types_submsg_encode(&m->f8_sub_msg, out);
        if (err != OB_OK) {
            return err;
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    if (m->f9_string_arr_len > 0) {
        if (!ob_buf_append_tag(out, 9u, OB_WIRE_ARRAY)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_STRING) || !ob_buf_append_varint(out, m->f9_string_arr_len)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < m->f9_string_arr_len; i++) {
            if (!ob_buf_append_string_payload(out, m->f9_string_arr[i].data,
                                              m->f9_string_arr[i].len)) {
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    if (m->f10_uint32_arr_len > 0) {
        if (!ob_buf_append_tag(out, 10u, OB_WIRE_ARRAY)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_UINT) || !ob_buf_append_varint(out, m->f10_uint32_arr_len)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < m->f10_uint32_arr_len; i++) {
            if (!ob_buf_append_varint(out, m->f10_uint32_arr[i])) {
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    if (m->f11_sub_msg_arr_len > 0) {
        if (!ob_buf_append_tag(out, 11u, OB_WIRE_ARRAY)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_SUBMSG) ||
            !ob_buf_append_varint(out, m->f11_sub_msg_arr_len)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < m->f11_sub_msg_arr_len; i++) {
            size_t elp = ob_buf_begin_container(out);
            ob_status_t err = all_types_submsg_encode(&m->f11_sub_msg_arr[i], out);
            if (err != OB_OK) {
                return err;
            }
            if (!ob_buf_end_container(out, elp)) {
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    ob_status_t map_err = encode_map_str_u64(out, 12u, &m->f12_map_str_uint);
    if (map_err != OB_OK) {
        return map_err;
    }
    if (ob_f32_to_bits(m->f13_float32) != 0u && (!ob_buf_append_tag(out, 13u, OB_WIRE_FLOAT32) ||
                                                 !ob_buf_append_f32_le(out, m->f13_float32))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (ob_f64_to_bits(m->f14_float64) != 0u && (!ob_buf_append_tag(out, 14u, OB_WIRE_FLOAT64) ||
                                                 !ob_buf_append_f64_le(out, m->f14_float64))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->f15_fixed32 != 0 && (!ob_buf_append_tag(out, 15u, OB_WIRE_FIXED32) ||
                                !ob_buf_append_u32_le(out, m->f15_fixed32))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->f16_fixed64 != 0 && (!ob_buf_append_tag(out, 16u, OB_WIRE_FIXED64) ||
                                !ob_buf_append_u64_le(out, m->f16_fixed64))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->f20_overflow_str.len > 0 &&
        (!ob_buf_append_tag(out, 20u, OB_WIRE_STRING) ||
         !ob_buf_append_string_payload(out, m->f20_overflow_str.data, m->f20_overflow_str.len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    return OB_OK;
}

/* =========================================================================
 * TreeNode (Recursive)
 * ========================================================================= */

void ob_tree_node_free(ob_tree_node_t *m) {
    if (m == NULL) {
        return;
    }
    ob_str_free(&m->name);
    if (m->primary != NULL) {
        ob_tree_node_free(m->primary);
        free(m->primary);
    }
    for (size_t i = 0; i < m->children_len; i++) {
        ob_tree_node_free(&m->children[i]);
    }
    free(m->children);
    for (size_t i = 0; i < m->branches_len; i++) {
        ob_tree_node_free(m->branches[i]);
        free(m->branches[i]);
    }
    free(m->branches);
    ob_map_str_u64_free(&m->labels);
    memset(m, 0, sizeof(*m));
}

static ob_status_t tree_node_decode_inner(const uint8_t *data, size_t len, uint32_t depth,
                                          ob_decode_state_t *st, ob_tree_node_t *out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    size_t children_cap = out->children_len;
    size_t branches_cap = out->branches_len;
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
            err = ob_validate_field0(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->id = (uint32_t)v;
            }
            break;
        case 2u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK && !ob_str_assign(&out->name, sp, slen)) {
                    return OB_ERR_OUT_OF_MEMORY;
                }
            }
            break;
        case 3u:
            if (wt != OB_WIRE_SINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->weight = ob_zigzag_decode(v);
            }
            break;
        case 4u:
            if (wt != OB_WIRE_SUBMSG) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *sub = NULL;
                size_t slen = 0;
                err = ob_read_len_slice(data, len, pos, 0, &sub, &slen, &pos);
                if (err == OB_OK) {
                    if (out->primary == NULL) {
                        out->primary = (ob_tree_node_t *)calloc(1u, sizeof(ob_tree_node_t));
                        if (out->primary == NULL) {
                            return OB_ERR_OUT_OF_MEMORY;
                        }
                    }
                    err = tree_node_decode_inner(sub, slen, depth + 1u, st, out->primary);
                }
            }
            break;
        case 5u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else if (depth + 1u > st->max_depth) {
                return OB_ERR_DEPTH_EXCEEDED;
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    ob_array_hdr_t ah;
                    if (!ob_parse_array_header(body, blen, &ah) || ah.elem_wt != OB_WIRE_SUBMSG) {
                        err = OB_ERR_INVALID_CONTAINER;
                    } else if (!ob_charge_elements(st, ah.count)) {
                        err = OB_ERR_LIMIT_EXCEEDED;
                    } else {
                        out->has_children = true;
                        if (ah.count > 0) {
                            void *raw_ch = (void *)out->children;
                            if (!ob_grow_heap_array(&raw_ch, &children_cap, out->children_len,
                                                    ah.count, sizeof(ob_tree_node_t))) {
                                return OB_ERR_OUT_OF_MEMORY;
                            }
                            out->children = (ob_tree_node_t *)raw_ch;
                            size_t p = ah.body_pos;
                            for (size_t i = 0; i < ah.count; i++) {
                                const uint8_t *sub = NULL;
                                size_t slen = 0;
                                err = ob_read_len_slice(body, blen, p, 0, &sub, &slen, &p);
                                if (err != OB_OK) {
                                    break;
                                }
                                ob_tree_node_t *dst = &out->children[out->children_len++];
                                memset(dst, 0, sizeof(*dst));
                                err = tree_node_decode_inner(sub, slen, depth + 2u, st, dst);
                                if (err != OB_OK) {
                                    break;
                                }
                            }
                            if (err == OB_OK && p != blen) {
                                err = OB_ERR_TRAILING_BYTES;
                            }
                        }
                    }
                }
            }
            break;
        case 6u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else if (depth + 1u > st->max_depth) {
                return OB_ERR_DEPTH_EXCEEDED;
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    ob_array_hdr_t ah;
                    if (!ob_parse_array_header(body, blen, &ah) || ah.elem_wt != OB_WIRE_SUBMSG) {
                        err = OB_ERR_INVALID_CONTAINER;
                    } else if (!ob_charge_elements(st, ah.count)) {
                        err = OB_ERR_LIMIT_EXCEEDED;
                    } else {
                        out->has_branches = true;
                        if (ah.count > 0) {
                            void *raw_br = (void *)out->branches;
                            if (!ob_grow_heap_array(&raw_br, &branches_cap, out->branches_len,
                                                    ah.count, sizeof(ob_tree_node_t *))) {
                                return OB_ERR_OUT_OF_MEMORY;
                            }
                            out->branches = (ob_tree_node_t **)raw_br;
                            size_t p = ah.body_pos;
                            for (size_t i = 0; i < ah.count; i++) {
                                const uint8_t *sub = NULL;
                                size_t slen = 0;
                                err = ob_read_len_slice(body, blen, p, 0, &sub, &slen, &p);
                                if (err != OB_OK) {
                                    break;
                                }
                                ob_tree_node_t *item =
                                    (ob_tree_node_t *)calloc(1u, sizeof(ob_tree_node_t));
                                if (item == NULL) {
                                    return OB_ERR_OUT_OF_MEMORY;
                                }
                                out->branches[out->branches_len++] = item;
                                err = tree_node_decode_inner(sub, slen, depth + 2u, st, item);
                                if (err != OB_OK) {
                                    break;
                                }
                            }
                            if (err == OB_OK && p != blen) {
                                err = OB_ERR_TRAILING_BYTES;
                            }
                        }
                    }
                }
            }
            break;
        case 7u:
            if (wt != OB_WIRE_MAP) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else if (depth + 1u > st->max_depth) {
                return OB_ERR_DEPTH_EXCEEDED;
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 3u, &body, &blen, &pos);
                if (err == OB_OK) {
                    out->has_labels = true;
                    err = decode_map_str_u64_body(body, blen, &out->labels, st);
                }
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            break;
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}

ob_status_t ob_tree_node_decode(const uint8_t *data, size_t len, ob_tree_node_t *out) {
    if (OB_UNLIKELY(out == NULL || (data == NULL && len > 0))) {
        return OB_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (OB_UNLIKELY(len > OB_MAX_MESSAGE_BYTES)) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    ob_decode_state_t st;
    ob_decode_state_init(&st);
    ob_status_t err = tree_node_decode_inner(data, len, 0, &st, out);
    if (err != OB_OK) {
        ob_tree_node_free(out);
    }
    return err;
}

static ob_status_t tree_node_encode_inner(const ob_tree_node_t *m, bool self_describing,
                                          ob_buf_t *out, uint32_t depth) {
    if (depth > OB_MAX_NESTING_DEPTH) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    if (self_describing) {
        static const ob_f0_field_t kTreeFields[] = {
            {1u, "id"},       {2u, "name"},     {3u, "weight"}, {4u, "primary"},
            {5u, "children"}, {6u, "branches"}, {7u, "labels"}};
        if (!append_f0_block(out, "TreeNode", kTreeFields, 7u, NULL, 0)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    if (m->id != 0 &&
        (!ob_buf_append_tag(out, 1u, OB_WIRE_UINT) || !ob_buf_append_varint(out, m->id))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->name.len > 0 && (!ob_buf_append_tag(out, 2u, OB_WIRE_STRING) ||
                            !ob_buf_append_string_payload(out, m->name.data, m->name.len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->weight != 0 && (!ob_buf_append_tag(out, 3u, OB_WIRE_SINT) ||
                           !ob_buf_append_varint(out, ob_zigzag_encode(m->weight)))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->primary != NULL) {
        if (!ob_buf_append_tag(out, 4u, OB_WIRE_SUBMSG)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        ob_status_t err = tree_node_encode_inner(m->primary, self_describing, out, depth + 1u);
        if (err != OB_OK) {
            return err;
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    if (m->has_children || m->children_len > 0) {
        if (!ob_buf_append_tag(out, 5u, OB_WIRE_ARRAY)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_SUBMSG) || !ob_buf_append_varint(out, m->children_len)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < m->children_len; i++) {
            size_t elp = ob_buf_begin_container(out);
            ob_status_t err =
                tree_node_encode_inner(&m->children[i], self_describing, out, depth + 2u);
            if (err != OB_OK) {
                return err;
            }
            if (!ob_buf_end_container(out, elp)) {
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    if (m->has_branches || m->branches_len > 0) {
        if (!ob_buf_append_tag(out, 6u, OB_WIRE_ARRAY)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_SUBMSG) || !ob_buf_append_varint(out, m->branches_len)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < m->branches_len; i++) {
            size_t elp = ob_buf_begin_container(out);
            ob_status_t err =
                tree_node_encode_inner(m->branches[i], self_describing, out, depth + 2u);
            if (err != OB_OK) {
                return err;
            }
            if (!ob_buf_end_container(out, elp)) {
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    return encode_map_str_u64_opt(out, 7u, &m->labels, m->has_labels);
}

ob_status_t ob_tree_node_encode(const ob_tree_node_t *m, bool self_describing, ob_buf_t *out) {
    return tree_node_encode_inner(m, self_describing, out, 0);
}

/* =========================================================================
 * NestedCluster / NestedRack / NestedServer / NestedNIC
 * ========================================================================= */

static void nested_nic_free(ob_nested_nic_t *n) {
    ob_str_free(&n->mac);
    free(n->ips);
    memset(n, 0, sizeof(*n));
}

static void nested_server_free(ob_nested_server_t *s) {
    ob_str_free(&s->hostname);
    for (size_t i = 0; i < s->nics_len; i++) {
        nested_nic_free(&s->nics[i]);
    }
    free(s->nics);
    memset(s, 0, sizeof(*s));
}

static void nested_rack_free(ob_nested_rack_t *r) {
    ob_str_free(&r->zone);
    for (size_t i = 0; i < r->servers_len; i++) {
        nested_server_free(&r->servers[i]);
    }
    free(r->servers);
    memset(r, 0, sizeof(*r));
}

void ob_nested_cluster_free(ob_nested_cluster_t *m) {
    if (m == NULL) {
        return;
    }
    ob_str_free(&m->cluster_name);
    for (size_t i = 0; i < m->racks_len; i++) {
        nested_rack_free(&m->racks[i]);
    }
    free(m->racks);
    memset(m, 0, sizeof(*m));
}

static ob_status_t nested_nic_decode(const uint8_t *data, size_t len, uint32_t depth,
                                     ob_decode_state_t *st, ob_nested_nic_t *out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    size_t ips_cap = out->ips_len;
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
            err = ob_validate_field0(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->if_index = (uint32_t)v;
            }
            break;
        case 2u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK && !ob_str_assign(&out->mac, sp, slen)) {
                    return OB_ERR_OUT_OF_MEMORY;
                }
            }
            break;
        case 3u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    err = decode_u32_arr_body(body, blen, &out->ips, &out->ips_len, &ips_cap, st);
                }
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            break;
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}

static ob_status_t nested_server_decode(const uint8_t *data, size_t len, uint32_t depth,
                                        ob_decode_state_t *st, ob_nested_server_t *out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    size_t nics_cap = out->nics_len;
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
            err = ob_validate_field0(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->server_id = (uint32_t)v;
            }
            break;
        case 2u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK && !ob_str_assign(&out->hostname, sp, slen)) {
                    return OB_ERR_OUT_OF_MEMORY;
                }
            }
            break;
        case 3u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    ob_array_hdr_t ah;
                    if (!ob_parse_array_header(body, blen, &ah) || ah.elem_wt != OB_WIRE_SUBMSG) {
                        err = OB_ERR_INVALID_CONTAINER;
                    } else if (!ob_charge_elements(st, ah.count)) {
                        err = OB_ERR_LIMIT_EXCEEDED;
                    } else if (ah.count > 0) {
                        void *raw_nics = (void *)out->nics;
                        if (!ob_grow_heap_array(&raw_nics, &nics_cap, out->nics_len, ah.count,
                                                sizeof(ob_nested_nic_t))) {
                            return OB_ERR_OUT_OF_MEMORY;
                        }
                        out->nics = (ob_nested_nic_t *)raw_nics;
                        size_t p = ah.body_pos;
                        for (size_t i = 0; i < ah.count; i++) {
                            const uint8_t *sub = NULL;
                            size_t slen = 0;
                            err = ob_read_len_slice(body, blen, p, 0, &sub, &slen, &p);
                            if (err != OB_OK) {
                                break;
                            }
                            ob_nested_nic_t *dst = &out->nics[out->nics_len++];
                            memset(dst, 0, sizeof(*dst));
                            err = nested_nic_decode(sub, slen, depth + 2u, st, dst);
                            if (err != OB_OK) {
                                break;
                            }
                        }
                        if (err == OB_OK && p != blen) {
                            err = OB_ERR_TRAILING_BYTES;
                        }
                    }
                }
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            break;
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}

static ob_status_t nested_rack_decode(const uint8_t *data, size_t len, uint32_t depth,
                                      ob_decode_state_t *st, ob_nested_rack_t *out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    size_t servers_cap = out->servers_len;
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
            err = ob_validate_field0(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    return err;
                }
                pos += vn;
                out->rack_id = (uint32_t)v;
            }
            break;
        case 2u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK && !ob_str_assign(&out->zone, sp, slen)) {
                    return OB_ERR_OUT_OF_MEMORY;
                }
            }
            break;
        case 3u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    ob_array_hdr_t ah;
                    if (!ob_parse_array_header(body, blen, &ah) || ah.elem_wt != OB_WIRE_SUBMSG) {
                        err = OB_ERR_INVALID_CONTAINER;
                    } else if (!ob_charge_elements(st, ah.count)) {
                        err = OB_ERR_LIMIT_EXCEEDED;
                    } else if (ah.count > 0) {
                        void *raw_srv = (void *)out->servers;
                        if (!ob_grow_heap_array(&raw_srv, &servers_cap, out->servers_len, ah.count,
                                                sizeof(ob_nested_server_t))) {
                            return OB_ERR_OUT_OF_MEMORY;
                        }
                        out->servers = (ob_nested_server_t *)raw_srv;
                        size_t p = ah.body_pos;
                        for (size_t i = 0; i < ah.count; i++) {
                            const uint8_t *sub = NULL;
                            size_t slen = 0;
                            err = ob_read_len_slice(body, blen, p, 0, &sub, &slen, &p);
                            if (err != OB_OK) {
                                break;
                            }
                            ob_nested_server_t *dst = &out->servers[out->servers_len++];
                            memset(dst, 0, sizeof(*dst));
                            err = nested_server_decode(sub, slen, depth + 2u, st, dst);
                            if (err != OB_OK) {
                                break;
                            }
                        }
                        if (err == OB_OK && p != blen) {
                            err = OB_ERR_TRAILING_BYTES;
                        }
                    }
                }
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            break;
        }
        if (err != OB_OK) {
            return err;
        }
    }
    return OB_OK;
}

ob_status_t ob_nested_cluster_decode(const uint8_t *data, size_t len, ob_nested_cluster_t *out) {
    if (OB_UNLIKELY(out == NULL || (data == NULL && len > 0))) {
        return OB_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (OB_UNLIKELY(len > OB_MAX_MESSAGE_BYTES)) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    ob_decode_state_t st;
    ob_decode_state_init(&st);
    size_t racks_cap = 0;
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        ob_status_t err = OB_OK;
        size_t tn = ob_varint_decode(data + pos, len - pos, &tag, &err);
        if (tn == 0) {
            ob_nested_cluster_free(out);
            return err;
        }
        if ((tag >> 4) > OB_MAX_FIELD_NUM) {
            ob_nested_cluster_free(out);
            return OB_ERR_INVALID_TAG;
        }
        pos += tn;
        uint32_t fnum = (uint32_t)(tag >> 4);
        uint8_t wt = (uint8_t)(tag & 0x0Fu);
        if (fnum == 0) {
            err = ob_validate_field0(data, len, pos, wt, 0, &st, &pos);
            if (err != OB_OK) {
                ob_nested_cluster_free(out);
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
            if (wt != OB_WIRE_STRING) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
                if (err == OB_OK && !ob_str_assign(&out->cluster_name, sp, slen)) {
                    err = OB_ERR_OUT_OF_MEMORY;
                }
            }
            break;
        case 2u:
            if (wt != OB_WIRE_ARRAY) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                const uint8_t *body = NULL;
                size_t blen = 0;
                err = ob_read_len_slice(data, len, pos, 2u, &body, &blen, &pos);
                if (err == OB_OK) {
                    ob_array_hdr_t ah;
                    if (!ob_parse_array_header(body, blen, &ah) || ah.elem_wt != OB_WIRE_SUBMSG) {
                        err = OB_ERR_INVALID_CONTAINER;
                    } else if (!ob_charge_elements(&st, ah.count)) {
                        err = OB_ERR_LIMIT_EXCEEDED;
                    } else if (ah.count > 0) {
                        void *raw_racks = (void *)out->racks;
                        if (!ob_grow_heap_array(&raw_racks, &racks_cap, out->racks_len, ah.count,
                                                sizeof(ob_nested_rack_t))) {
                            err = OB_ERR_OUT_OF_MEMORY;
                        } else {
                            out->racks = (ob_nested_rack_t *)raw_racks;
                            size_t p = ah.body_pos;
                            for (size_t i = 0; i < ah.count; i++) {
                                const uint8_t *sub = NULL;
                                size_t slen = 0;
                                err = ob_read_len_slice(body, blen, p, 0, &sub, &slen, &p);
                                if (err != OB_OK) {
                                    break;
                                }
                                ob_nested_rack_t *dst = &out->racks[out->racks_len++];
                                memset(dst, 0, sizeof(*dst));
                                err = nested_rack_decode(sub, slen, 2u, &st, dst);
                                if (err != OB_OK) {
                                    break;
                                }
                            }
                            if (err == OB_OK && p != blen) {
                                err = OB_ERR_TRAILING_BYTES;
                            }
                        }
                    }
                }
            }
            break;
        case 3u:
            if (wt != OB_WIRE_UINT) {
                err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            } else {
                uint64_t v = 0;
                size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
                if (vn == 0) {
                    ob_nested_cluster_free(out);
                    return err;
                }
                pos += vn;
                out->epoch = v;
            }
            break;
        default:
            err = ob_validate_value(data, len, pos, wt, 0, &st, &pos);
            break;
        }
        if (err != OB_OK) {
            ob_nested_cluster_free(out);
            return err;
        }
    }
    return OB_OK;
}

static ob_status_t nested_nic_encode(const ob_nested_nic_t *n, ob_buf_t *out) {
    if (n->if_index != 0 &&
        (!ob_buf_append_tag(out, 1u, OB_WIRE_UINT) || !ob_buf_append_varint(out, n->if_index))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (n->mac.len > 0 && (!ob_buf_append_tag(out, 2u, OB_WIRE_STRING) ||
                           !ob_buf_append_string_payload(out, n->mac.data, n->mac.len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (n->ips_len > 0) {
        if (!ob_buf_append_tag(out, 3u, OB_WIRE_ARRAY)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_UINT) || !ob_buf_append_varint(out, n->ips_len)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < n->ips_len; i++) {
            if (!ob_buf_append_varint(out, n->ips[i])) {
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    return OB_OK;
}

static ob_status_t nested_server_encode(const ob_nested_server_t *s, ob_buf_t *out) {
    if (s->server_id != 0 &&
        (!ob_buf_append_tag(out, 1u, OB_WIRE_UINT) || !ob_buf_append_varint(out, s->server_id))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (s->hostname.len > 0 &&
        (!ob_buf_append_tag(out, 2u, OB_WIRE_STRING) ||
         !ob_buf_append_string_payload(out, s->hostname.data, s->hostname.len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (s->nics_len > 0) {
        if (!ob_buf_append_tag(out, 3u, OB_WIRE_ARRAY)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_SUBMSG) || !ob_buf_append_varint(out, s->nics_len)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < s->nics_len; i++) {
            size_t elp = ob_buf_begin_container(out);
            ob_status_t err = nested_nic_encode(&s->nics[i], out);
            if (err != OB_OK) {
                return err;
            }
            if (!ob_buf_end_container(out, elp)) {
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    return OB_OK;
}

static ob_status_t nested_rack_encode(const ob_nested_rack_t *r, ob_buf_t *out) {
    if (r->rack_id != 0 &&
        (!ob_buf_append_tag(out, 1u, OB_WIRE_UINT) || !ob_buf_append_varint(out, r->rack_id))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (r->zone.len > 0 && (!ob_buf_append_tag(out, 2u, OB_WIRE_STRING) ||
                            !ob_buf_append_string_payload(out, r->zone.data, r->zone.len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (r->servers_len > 0) {
        if (!ob_buf_append_tag(out, 3u, OB_WIRE_ARRAY)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_SUBMSG) || !ob_buf_append_varint(out, r->servers_len)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < r->servers_len; i++) {
            size_t elp = ob_buf_begin_container(out);
            ob_status_t err = nested_server_encode(&r->servers[i], out);
            if (err != OB_OK) {
                return err;
            }
            if (!ob_buf_end_container(out, elp)) {
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    return OB_OK;
}

ob_status_t ob_nested_cluster_encode(const ob_nested_cluster_t *m, bool self_describing,
                                     ob_buf_t *out) {
    if (self_describing) {
        static const ob_f0_field_t kFields[] = {{1u, "cluster_name"}, {2u, "racks"}, {3u, "epoch"}};
        if (!append_f0_block(out, "NestedCluster", kFields, 3u, NULL, 0)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    if (m->cluster_name.len > 0 &&
        (!ob_buf_append_tag(out, 1u, OB_WIRE_STRING) ||
         !ob_buf_append_string_payload(out, m->cluster_name.data, m->cluster_name.len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (m->racks_len > 0) {
        if (!ob_buf_append_tag(out, 2u, OB_WIRE_ARRAY)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_SUBMSG) || !ob_buf_append_varint(out, m->racks_len)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < m->racks_len; i++) {
            size_t elp = ob_buf_begin_container(out);
            ob_status_t err = nested_rack_encode(&m->racks[i], out);
            if (err != OB_OK) {
                return err;
            }
            if (!ob_buf_end_container(out, elp)) {
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
        if (!ob_buf_end_container(out, lp)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    if (m->epoch != 0 &&
        (!ob_buf_append_tag(out, 3u, OB_WIRE_UINT) || !ob_buf_append_varint(out, m->epoch))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    return OB_OK;
}
