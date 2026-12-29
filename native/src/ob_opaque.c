#include "ob_internal.h"

#include <string.h>

static inline bool decode_tag_inline(const uint8_t *buf, size_t len, size_t *pos, uint32_t *fnum,
                                     uint8_t *wt) {
    size_t p = *pos;
    if (OB_UNLIKELY(p >= len)) {
        return false;
    }
    uint8_t b0 = buf[p];
    if (OB_LIKELY((b0 & 1u) != 0u)) {
        *fnum = (uint32_t)(b0 >> 5);
        *wt = (uint8_t)((b0 >> 1) & 0x0Fu);
        *pos = p + 1u;
        return true;
    }
    if ((b0 & 2u) != 0u) {
        if (OB_UNLIKELY(len - p < 2u)) {
            return false;
        }
        uint16_t u = (uint16_t)(ob_load_u16_unaligned(buf + p) >> 2);
        *fnum = (uint32_t)(u >> 4);
        *wt = (uint8_t)(u & 0x0Fu);
        *pos = p + 2u;
        return true;
    }
    uint64_t tag = 0;
    size_t tn = ob_varint_decode_fast(buf + p, len - p, &tag);
    if (OB_UNLIKELY(tn == 0 || (tag >> 4) > OB_MAX_FIELD_NUM)) {
        return false;
    }
    *fnum = (uint32_t)(tag >> 4);
    *wt = (uint8_t)(tag & 0x0Fu);
    *pos = p + tn;
    return true;
}

bool ob_opaque_find_field(const uint8_t *packet, size_t packet_len, uint32_t field_num,
                          ob_opaque_field_t *out) {
    if (OB_UNLIKELY(packet == NULL && packet_len > 0)) {
        return false;
    }
    bool found = false;
    size_t pos = 0;
    while (pos < packet_len) {
        size_t tag_off = pos;
        uint32_t fnum = 0;
        uint8_t wt = 0;
        if (OB_UNLIKELY(!decode_tag_inline(packet, packet_len, &pos, &fnum, &wt))) {
            return false;
        }
        size_t payload_off = pos;
        size_t next_pos = 0;
        if (OB_UNLIKELY(!ob_hop_value_inline(packet, packet_len, pos, wt, &next_pos))) {
            return false;
        }
        if (fnum == field_num) {
            if (out != NULL) {
                out->field_num = fnum;
                out->wire_type = wt;
                out->tag_offset = tag_off;
                out->payload_offset = payload_off;
                out->end_offset = next_pos;
            }
            found = true;
        }
        pos = next_pos;
    }
    return found;
}

bool ob_opaque_find_two(const uint8_t *packet, size_t packet_len, uint32_t fnum_a,
                        ob_opaque_field_t *out_a, bool *found_a, uint32_t fnum_b,
                        ob_opaque_field_t *out_b, bool *found_b, bool *dup_b) {
    *found_a = false;
    *found_b = false;
    *dup_b = false;
    if (OB_UNLIKELY(packet == NULL && packet_len > 0)) {
        return false;
    }
    size_t pos = 0;
    while (pos < packet_len) {
        size_t tag_off = pos;
        uint32_t fnum = 0;
        uint8_t wt = 0;
        if (OB_UNLIKELY(!decode_tag_inline(packet, packet_len, &pos, &fnum, &wt))) {
            return false;
        }
        size_t payload_off = pos;
        size_t next_pos = 0;
        if (OB_UNLIKELY(!ob_hop_value_inline(packet, packet_len, pos, wt, &next_pos))) {
            return false;
        }
        if (fnum == fnum_a) {
            out_a->field_num = fnum;
            out_a->wire_type = wt;
            out_a->tag_offset = tag_off;
            out_a->payload_offset = payload_off;
            out_a->end_offset = next_pos;
            *found_a = true;
        } else if (fnum == fnum_b) {
            if (*found_b) {
                *dup_b = true;
            }
            out_b->field_num = fnum;
            out_b->wire_type = wt;
            out_b->tag_offset = tag_off;
            out_b->payload_offset = payload_off;
            out_b->end_offset = next_pos;
            *found_b = true;
        }
        pos = next_pos;
    }
    return true;
}

bool ob_opaque_get_u64(const uint8_t *packet, size_t packet_len, uint32_t field_num,
                       uint64_t *out) {
    ob_opaque_field_t f = {0};
    if (!ob_opaque_find_field(packet, packet_len, field_num, &f)) {
        return false;
    }
    if (f.wire_type == OB_WIRE_UINT) {
        return ob_varint_decode_fast(packet + f.payload_offset, f.end_offset - f.payload_offset,
                                     out) > 0;
    }
    if (f.wire_type == OB_WIRE_FIXED64 && (f.end_offset - f.payload_offset) == 8u) {
        *out = ob_load_u64_unaligned(packet + f.payload_offset);
        return true;
    }
    if (f.wire_type == OB_WIRE_FIXED32 && (f.end_offset - f.payload_offset) == 4u) {
        *out = (uint64_t)ob_load_u32_unaligned(packet + f.payload_offset);
        return true;
    }
    return false;
}

bool ob_opaque_get_string(const uint8_t *packet, size_t packet_len, uint32_t field_num,
                          const uint8_t **ptr_out, size_t *len_out) {
    ob_opaque_field_t f = {0};
    if (!ob_opaque_find_field(packet, packet_len, field_num, &f)) {
        return false;
    }
    if (OB_UNLIKELY(f.wire_type != OB_WIRE_STRING)) {
        return false;
    }
    uint64_t slen = 0;
    size_t vn =
        ob_varint_decode_fast(packet + f.payload_offset, f.end_offset - f.payload_offset, &slen);
    if (OB_UNLIKELY(vn == 0 || slen != (uint64_t)(f.end_offset - f.payload_offset - vn))) {
        return false;
    }
    const uint8_t *sp = packet + f.payload_offset + vn;
    size_t n = (size_t)slen;
    if (OB_UNLIKELY(!ob_is_ascii_simd(sp, n) && !ob_valid_utf8(sp, n))) {
        return false;
    }
    *ptr_out = sp;
    *len_out = n;
    return true;
}

bool ob_opaque_get_submsg(const uint8_t *packet, size_t packet_len, uint32_t field_num,
                          const uint8_t **ptr_out, size_t *len_out) {
    ob_opaque_field_t f = {0};
    if (!ob_opaque_find_field(packet, packet_len, field_num, &f)) {
        return false;
    }
    if (OB_UNLIKELY(f.wire_type != OB_WIRE_SUBMSG)) {
        return false;
    }
    uint64_t slen = 0;
    size_t vn =
        ob_varint_decode_fast(packet + f.payload_offset, f.end_offset - f.payload_offset, &slen);
    if (OB_UNLIKELY(vn == 0 || slen != (uint64_t)(f.end_offset - f.payload_offset - vn))) {
        return false;
    }
    *ptr_out = packet + f.payload_offset + vn;
    *len_out = (size_t)slen;
    return true;
}

static ob_status_t opaque_find_field_checked(const uint8_t *packet, size_t packet_len,
                                             uint32_t field_num, ob_opaque_field_t *out,
                                             bool *found_out) {
    *found_out = false;
    if (OB_UNLIKELY(packet == NULL && packet_len > 0)) {
        return OB_ERR_INVALID_ARG;
    }
    size_t pos = 0;
    while (pos < packet_len) {
        size_t tag_off = pos;
        uint32_t fnum = 0;
        uint8_t wt = 0;
        if (OB_UNLIKELY(!decode_tag_inline(packet, packet_len, &pos, &fnum, &wt))) {
            return OB_ERR_INVALID_TAG;
        }
        size_t payload_off = pos;
        size_t next_pos = 0;
        if (OB_UNLIKELY(!ob_hop_value_inline(packet, packet_len, pos, wt, &next_pos))) {
            return OB_ERR_TRUNCATED;
        }
        if (fnum == field_num) {
            if (out != NULL) {
                out->field_num = fnum;
                out->wire_type = wt;
                out->tag_offset = tag_off;
                out->payload_offset = payload_off;
                out->end_offset = next_pos;
            }
            *found_out = true;
        }
        pos = next_pos;
    }
    return OB_OK;
}

ob_status_t ob_opaque_splice(const uint8_t *packet, size_t packet_len, uint32_t field_num,
                             const uint8_t *raw_replacement, size_t raw_replacement_len,
                             ob_buf_t *out) {
    if (OB_UNLIKELY(out == NULL || field_num == 0 || field_num > OB_MAX_FIELD_NUM ||
                    (packet == NULL && packet_len > 0) ||
                    (raw_replacement == NULL && raw_replacement_len > 0))) {
        return OB_ERR_INVALID_ARG;
    }
    if (OB_UNLIKELY(raw_replacement_len > SIZE_MAX - packet_len)) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    if (OB_UNLIKELY(!ob_buf_reserve(out, packet_len + raw_replacement_len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }

    uint8_t *dst = out->data + out->len;
    bool emitted = false;
    size_t copy_start = 0;
    size_t pos = 0;
    while (pos < packet_len) {
        size_t tag_off = pos;
        uint32_t fnum = 0;
        uint8_t wt = 0;
        if (OB_UNLIKELY(!decode_tag_inline(packet, packet_len, &pos, &fnum, &wt))) {
            return OB_ERR_INVALID_TAG;
        }
        size_t next_pos = 0;
        if (OB_UNLIKELY(!ob_hop_value_inline(packet, packet_len, pos, wt, &next_pos))) {
            return OB_ERR_TRUNCATED;
        }
        if (fnum == field_num) {
            size_t chunk = tag_off - copy_start;
            if (chunk > 0) {
                memcpy(dst, packet + copy_start, chunk);
                dst += chunk;
            }
            if (!emitted && raw_replacement_len > 0) {
                memcpy(dst, raw_replacement, raw_replacement_len);
                dst += raw_replacement_len;
                emitted = true;
            }
            copy_start = next_pos;
        }
        pos = next_pos;
    }

    size_t tail = packet_len - copy_start;
    if (tail > 0) {
        memcpy(dst, packet + copy_start, tail);
        dst += tail;
    }
    if (!emitted && raw_replacement_len > 0) {
        memcpy(dst, raw_replacement, raw_replacement_len);
        dst += raw_replacement_len;
    }
    out->len = (size_t)(dst - out->data);
    return OB_OK;
}

ob_status_t ob_opaque_splice_submsg_field(const uint8_t *packet, size_t packet_len,
                                          uint32_t outer_fnum, uint32_t inner_fnum,
                                          const uint8_t *inner_repl, size_t inner_repl_len,
                                          ob_buf_t *out) {
    if (OB_UNLIKELY(out == NULL || outer_fnum == 0 || outer_fnum > OB_MAX_FIELD_NUM ||
                    inner_fnum == 0 || inner_fnum > OB_MAX_FIELD_NUM ||
                    (packet == NULL && packet_len > 0) ||
                    (inner_repl == NULL && inner_repl_len > 0))) {
        return OB_ERR_INVALID_ARG;
    }
    if (OB_UNLIKELY(inner_repl_len > SIZE_MAX - packet_len)) {
        return OB_ERR_OUT_OF_MEMORY;
    }

    /* Locate outer submessage span using fast header-hop while validating outer framing. */
    ob_opaque_field_t outer = {0};
    bool has_outer = false;
    ob_status_t err = opaque_find_field_checked(packet, packet_len, outer_fnum, &outer, &has_outer);
    if (err != OB_OK) {
        return err;
    }
    if (!has_outer || outer.wire_type != OB_WIRE_SUBMSG) {
        return OB_ERR_INVALID_TAG;
    }
    uint64_t inner_len64 = 0;
    size_t outer_len_vn = ob_varint_decode_fast(
        packet + outer.payload_offset, outer.end_offset - outer.payload_offset, &inner_len64);
    if (OB_UNLIKELY(outer_len_vn == 0 ||
                    inner_len64 !=
                        (uint64_t)(outer.end_offset - outer.payload_offset - outer_len_vn))) {
        return OB_ERR_TRUNCATED;
    }
    const uint8_t *inner_buf = packet + outer.payload_offset + outer_len_vn;
    size_t inner_len = (size_t)inner_len64;

    /* Pass 1 over inner submessage: validate framing and measure removed bytes for all duplicates. */
    size_t removed_inner = 0;
    size_t ipos = 0;
    while (ipos < inner_len) {
        size_t tag_off = ipos;
        uint32_t fnum = 0;
        uint8_t wt = 0;
        if (OB_UNLIKELY(!decode_tag_inline(inner_buf, inner_len, &ipos, &fnum, &wt))) {
            return OB_ERR_INVALID_TAG;
        }
        size_t next_pos = 0;
        if (OB_UNLIKELY(!ob_hop_value_inline(inner_buf, inner_len, ipos, wt, &next_pos))) {
            return OB_ERR_TRUNCATED;
        }
        if (fnum == inner_fnum) {
            removed_inner += (next_pos - tag_off);
        }
        ipos = next_pos;
    }

    size_t kept_inner = inner_len - removed_inner;
    if (OB_UNLIKELY(inner_repl_len > SIZE_MAX - kept_inner)) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    size_t new_inner_len = kept_inner + inner_repl_len;
    uint64_t outer_tag_val = ((uint64_t)outer_fnum << 4) | (uint64_t)OB_WIRE_SUBMSG;
    size_t outer_tag_sz = ob_varint_size_inline(outer_tag_val);
    size_t outer_len_sz = ob_varint_size_inline((uint64_t)new_inner_len);
    size_t outer_tail = packet_len - outer.end_offset;
    size_t fixed_part = outer.tag_offset + outer_tag_sz + outer_len_sz;
    if (OB_UNLIKELY(new_inner_len > SIZE_MAX - fixed_part ||
                    outer_tail > SIZE_MAX - (fixed_part + new_inner_len))) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    size_t total_out = fixed_part + new_inner_len + outer_tail;

    if (OB_UNLIKELY(!ob_buf_reserve(out, total_out))) {
        return OB_ERR_OUT_OF_MEMORY;
    }

    uint8_t *dst = out->data + out->len;
    if (outer.tag_offset > 0) {
        memcpy(dst, packet, outer.tag_offset);
        dst += outer.tag_offset;
    }
    dst = ob_put_varint_fast(dst, outer_tag_val);
    dst = ob_put_varint_fast(dst, (uint64_t)new_inner_len);

    /* Pass 2 over inner submessage: strip all occurrences of inner_fnum and emit replacement once. */
    bool emitted = false;
    size_t copy_start = 0;
    ipos = 0;
    while (ipos < inner_len) {
        size_t tag_off = ipos;
        uint32_t fnum = 0;
        uint8_t wt = 0;
        decode_tag_inline(inner_buf, inner_len, &ipos, &fnum, &wt);
        size_t next_pos = 0;
        ob_hop_value_inline(inner_buf, inner_len, ipos, wt, &next_pos);
        if (fnum == inner_fnum) {
            size_t chunk = tag_off - copy_start;
            if (chunk > 0) {
                memcpy(dst, inner_buf + copy_start, chunk);
                dst += chunk;
            }
            if (!emitted && inner_repl_len > 0) {
                memcpy(dst, inner_repl, inner_repl_len);
                dst += inner_repl_len;
                emitted = true;
            }
            copy_start = next_pos;
        }
        ipos = next_pos;
    }
    size_t inner_tail = inner_len - copy_start;
    if (inner_tail > 0) {
        memcpy(dst, inner_buf + copy_start, inner_tail);
        dst += inner_tail;
    }
    if (!emitted && inner_repl_len > 0) {
        memcpy(dst, inner_repl, inner_repl_len);
        dst += inner_repl_len;
    }

    if (outer_tail > 0) {
        memcpy(dst, packet + outer.end_offset, outer_tail);
        dst += outer_tail;
    }
    out->len = (size_t)(dst - out->data);
    return OB_OK;
}
