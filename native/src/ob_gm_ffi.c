#include "ob_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Static scratch storage for GameMaker const char* returns (GM copies returned strings). */
static char g_last_error[256] = "";
static char *g_json_scratch = NULL;
static size_t g_json_scratch_cap = 0;

static void gm_set_error(ob_status_t status) {
    if (status == OB_OK) {
        g_last_error[0] = '\0';
        return;
    }
    const char *msg = ob_status_string(status);
    size_t n = strlen(msg);
    if (n >= sizeof(g_last_error)) {
        n = sizeof(g_last_error) - 1u;
    }
    memcpy(g_last_error, msg, n);
    g_last_error[n] = '\0';
}

static bool gm_size_from_double(double v, size_t *out) {
    if (!isfinite(v) || v < 0.0 || v > (double)OB_MAX_MESSAGE_BYTES) {
        return false;
    }
    *out = (size_t)v;
    return true;
}

static bool gm_fnum_from_double(double v, uint32_t *out) {
    if (!isfinite(v) || v < 1.0 || v > (double)OB_MAX_FIELD_NUM) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

OMNIBUF_GM_EXPORT const char *omnibuf_gm_version(void) {
    return OB_GM_VERSION;
}

OMNIBUF_GM_EXPORT const char *omnibuf_gm_last_error(void) {
    return g_last_error;
}

OMNIBUF_GM_EXPORT double omnibuf_gm_validate(const char *buf_ptr, double buf_len) {
    size_t len = 0;
    if (!gm_size_from_double(buf_len, &len) || (buf_ptr == NULL && len > 0)) {
        gm_set_error(OB_ERR_INVALID_ARG);
        return 0.0;
    }
    ob_decode_state_t st;
    ob_decode_state_init(&st);
    ob_status_t err = ob_validate_message((const uint8_t *)buf_ptr, len, 0, &st);
    gm_set_error(err);
    return (err == OB_OK) ? 1.0 : 0.0;
}

OMNIBUF_GM_EXPORT const char *omnibuf_gm_decode_blind_json(const char *buf_ptr, double buf_len) {
    size_t len = 0;
    if (!gm_size_from_double(buf_len, &len) || (buf_ptr == NULL && len > 0)) {
        gm_set_error(OB_ERR_INVALID_ARG);
        return "";
    }
    ob_buf_t out;
    ob_buf_init(&out);
    ob_status_t err = ob_blind_decode_json((const uint8_t *)buf_ptr, len, &out);
    if (err != OB_OK) {
        ob_buf_free(&out);
        gm_set_error(err);
        return "";
    }
    if (out.len + 1u > g_json_scratch_cap) {
        size_t ncap = out.len + 1u;
        char *next = (char *)realloc(g_json_scratch, ncap);
        if (next == NULL) {
            ob_buf_free(&out);
            gm_set_error(OB_ERR_OUT_OF_MEMORY);
            return "";
        }
        g_json_scratch = next;
        g_json_scratch_cap = ncap;
    }
    if (out.len > 0) {
        memcpy(g_json_scratch, out.data, out.len);
    }
    g_json_scratch[out.len] = '\0';
    ob_buf_free(&out);
    gm_set_error(OB_OK);
    return g_json_scratch;
}

OMNIBUF_GM_EXPORT double omnibuf_gm_decode_blind_json_into(const char *in_ptr, double in_len,
                                                           char *out_ptr, double out_cap) {
    size_t ilen = 0;
    size_t cap = 0;
    if (!gm_size_from_double(in_len, &ilen) || !gm_size_from_double(out_cap, &cap) ||
        (in_ptr == NULL && ilen > 0)) {
        gm_set_error(OB_ERR_INVALID_ARG);
        return -1.0;
    }
    ob_buf_t out;
    ob_buf_init(&out);
    ob_status_t err = ob_blind_decode_json((const uint8_t *)in_ptr, ilen, &out);
    if (err != OB_OK) {
        ob_buf_free(&out);
        gm_set_error(err);
        return -1.0;
    }
    size_t needed = out.len;
    if (out_ptr == NULL || cap < needed) {
        ob_buf_free(&out);
        gm_set_error(OB_ERR_BUFFER_TOO_SMALL);
        return -((double)needed);
    }
    if (needed > 0) {
        memcpy(out_ptr, out.data, needed);
    }
    if (cap > needed) {
        out_ptr[needed] = '\0';
    }
    ob_buf_free(&out);
    gm_set_error(OB_OK);
    return (double)needed;
}

OMNIBUF_GM_EXPORT double omnibuf_gm_encode_blind_json(const char *json_str, char *out_ptr,
                                                      double out_cap, double self_describing) {
    size_t cap = 0;
    if (json_str == NULL || !gm_size_from_double(out_cap, &cap)) {
        gm_set_error(OB_ERR_INVALID_ARG);
        return -1.0;
    }
    ob_buf_t wire;
    ob_buf_init(&wire);
    ob_status_t err =
        ob_blind_encode_json(json_str, strlen(json_str), self_describing != 0.0, &wire);
    if (err != OB_OK) {
        ob_buf_free(&wire);
        gm_set_error(err);
        return -1.0;
    }
    size_t needed = wire.len;
    if (out_ptr == NULL || cap < needed) {
        ob_buf_free(&wire);
        gm_set_error(OB_ERR_BUFFER_TOO_SMALL);
        return -((double)needed);
    }
    if (needed > 0) {
        memcpy(out_ptr, wire.data, needed);
    }
    ob_buf_free(&wire);
    gm_set_error(OB_OK);
    return (double)needed;
}

OMNIBUF_GM_EXPORT double omnibuf_gm_opaque_has_field(const char *buf_ptr, double buf_len,
                                                     double field_num) {
    size_t len = 0;
    uint32_t fnum = 0;
    if (!gm_size_from_double(buf_len, &len) || !gm_fnum_from_double(field_num, &fnum) ||
        (buf_ptr == NULL && len > 0)) {
        gm_set_error(OB_ERR_INVALID_ARG);
        return 0.0;
    }
    ob_opaque_field_t f;
    bool found = ob_opaque_find_field((const uint8_t *)buf_ptr, len, fnum, &f);
    gm_set_error(OB_OK);
    return found ? 1.0 : 0.0;
}

OMNIBUF_GM_EXPORT double omnibuf_gm_opaque_field_offset(const char *buf_ptr, double buf_len,
                                                        double field_num) {
    size_t len = 0;
    uint32_t fnum = 0;
    if (!gm_size_from_double(buf_len, &len) || !gm_fnum_from_double(field_num, &fnum) ||
        (buf_ptr == NULL && len > 0)) {
        gm_set_error(OB_ERR_INVALID_ARG);
        return -1.0;
    }
    ob_opaque_field_t f;
    if (!ob_opaque_find_field((const uint8_t *)buf_ptr, len, fnum, &f)) {
        return -1.0;
    }
    gm_set_error(OB_OK);
    return (double)f.payload_offset;
}

OMNIBUF_GM_EXPORT double omnibuf_gm_opaque_field_wire_type(const char *buf_ptr, double buf_len,
                                                           double field_num) {
    size_t len = 0;
    uint32_t fnum = 0;
    if (!gm_size_from_double(buf_len, &len) || !gm_fnum_from_double(field_num, &fnum) ||
        (buf_ptr == NULL && len > 0)) {
        gm_set_error(OB_ERR_INVALID_ARG);
        return -1.0;
    }
    ob_opaque_field_t f;
    if (!ob_opaque_find_field((const uint8_t *)buf_ptr, len, fnum, &f)) {
        return -1.0;
    }
    gm_set_error(OB_OK);
    return (double)f.wire_type;
}

OMNIBUF_GM_EXPORT double omnibuf_gm_opaque_splice(const char *in_ptr, double in_len,
                                                  double field_num, const char *replacement_ptr,
                                                  double replacement_len, char *out_ptr,
                                                  double out_cap) {
    size_t ilen = 0;
    size_t rlen = 0;
    size_t cap = 0;
    uint32_t fnum = 0;
    if (!gm_size_from_double(in_len, &ilen) || !gm_size_from_double(replacement_len, &rlen) ||
        !gm_size_from_double(out_cap, &cap) || !gm_fnum_from_double(field_num, &fnum) ||
        (in_ptr == NULL && ilen > 0) || (replacement_ptr == NULL && rlen > 0)) {
        gm_set_error(OB_ERR_INVALID_ARG);
        return -1.0;
    }
    ob_buf_t out;
    ob_buf_init(&out);
    ob_status_t err = ob_opaque_splice((const uint8_t *)in_ptr, ilen, fnum,
                                       (const uint8_t *)replacement_ptr, rlen, &out);
    if (err != OB_OK) {
        ob_buf_free(&out);
        gm_set_error(err);
        return -1.0;
    }
    size_t needed = out.len;
    if (out_ptr == NULL || cap < needed) {
        ob_buf_free(&out);
        gm_set_error(OB_ERR_BUFFER_TOO_SMALL);
        return -((double)needed);
    }
    if (needed > 0) {
        memcpy(out_ptr, out.data, needed);
    }
    ob_buf_free(&out);
    gm_set_error(OB_OK);
    return (double)needed;
}

OMNIBUF_GM_EXPORT double omnibuf_gm_varint_encode(double value, char *out_ptr, double out_cap) {
    size_t cap = 0;
    if (!isfinite(value) || value < 0.0 || value >= 18446744073709551616.0 ||
        !gm_size_from_double(out_cap, &cap)) {
        gm_set_error(OB_ERR_INVALID_ARG);
        return -1.0;
    }
    uint8_t tmp[9];
    size_t n = ob_varint_encode((uint64_t)value, tmp);
    if (out_ptr == NULL || cap < n) {
        gm_set_error(OB_ERR_BUFFER_TOO_SMALL);
        return -((double)n);
    }
    memcpy(out_ptr, tmp, n);
    gm_set_error(OB_OK);
    return (double)n;
}

OMNIBUF_GM_EXPORT double omnibuf_gm_varint_decode(const char *buf_ptr, double buf_len) {
    size_t len = 0;
    if (!gm_size_from_double(buf_len, &len) || (buf_ptr == NULL && len > 0)) {
        gm_set_error(OB_ERR_INVALID_ARG);
        return -1.0;
    }
    uint64_t v = 0;
    ob_status_t err = OB_OK;
    size_t n = ob_varint_decode((const uint8_t *)buf_ptr, len, &v, &err);
    gm_set_error(err);
    if (n == 0) {
        return -1.0;
    }
    return (double)v;
}
