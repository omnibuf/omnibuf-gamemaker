#include "ob_internal.h"

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Field #0 SchemaMeta Tree (for Blind Decode)
 * ========================================================================= */

typedef struct ob_smeta ob_smeta_t;

typedef struct ob_smeta_field {
    uint32_t field_num;
    char *name;
    size_t name_len;
} ob_smeta_field_t;

typedef struct ob_smeta_child {
    uint32_t field_num;
    ob_smeta_t *child;
} ob_smeta_child_t;

struct ob_smeta {
    char *type_name;
    size_t type_name_len;
    ob_smeta_field_t *fields;
    size_t fields_len;
    size_t fields_cap;
    ob_smeta_child_t *children;
    size_t children_len;
    size_t children_cap;
};

typedef struct ob_schema_chain {
    const ob_smeta_t *local;
    const struct ob_schema_chain *parent;
} ob_schema_chain_t;

static char *ob_strndup_mem(const char *s, size_t len) {
    char *p = (char *)malloc(len + 1u);
    if (p == NULL) {
        return NULL;
    }
    if (len > 0) {
        memcpy(p, s, len);
    }
    p[len] = '\0';
    return p;
}

static ob_smeta_t *smeta_new(void) {
    return (ob_smeta_t *)calloc(1u, sizeof(ob_smeta_t));
}

static void smeta_free(ob_smeta_t *m) {
    if (m == NULL) {
        return;
    }
    free(m->type_name);
    for (size_t i = 0; i < m->fields_len; i++) {
        free(m->fields[i].name);
    }
    free(m->fields);
    for (size_t i = 0; i < m->children_len; i++) {
        smeta_free(m->children[i].child);
    }
    free(m->children);
    free(m);
}

static bool smeta_set_field(ob_smeta_t *m, uint32_t fnum, const char *name, size_t name_len) {
    for (size_t i = 0; i < m->fields_len; i++) {
        if (m->fields[i].field_num == fnum) {
            char *copy = ob_strndup_mem(name, name_len);
            if (copy == NULL) {
                return false;
            }
            free(m->fields[i].name);
            m->fields[i].name = copy;
            m->fields[i].name_len = name_len;
            return true;
        }
    }
    if (m->fields_len == m->fields_cap) {
        size_t ncap = m->fields_cap == 0 ? 8u : m->fields_cap * 2u;
        ob_smeta_field_t *next =
            (ob_smeta_field_t *)realloc(m->fields, ncap * sizeof(ob_smeta_field_t));
        if (next == NULL) {
            return false;
        }
        m->fields = next;
        m->fields_cap = ncap;
    }
    char *copy = ob_strndup_mem(name, name_len);
    if (copy == NULL) {
        return false;
    }
    m->fields[m->fields_len].field_num = fnum;
    m->fields[m->fields_len].name = copy;
    m->fields[m->fields_len].name_len = name_len;
    m->fields_len++;
    return true;
}

static bool smeta_merge_in_place(ob_smeta_t *dst, ob_smeta_t *src, uint32_t depth);

static bool smeta_set_child(ob_smeta_t *m, uint32_t fnum, ob_smeta_t *child, bool merge_existing,
                            uint32_t depth) {
    for (size_t i = 0; i < m->children_len; i++) {
        if (m->children[i].field_num == fnum) {
            if (merge_existing && m->children[i].child != NULL) {
                bool ok = smeta_merge_in_place(m->children[i].child, child, depth);
                smeta_free(child);
                return ok;
            }
            smeta_free(m->children[i].child);
            m->children[i].child = child;
            return true;
        }
    }
    if (m->children_len == m->children_cap) {
        size_t ncap = m->children_cap == 0 ? 4u : m->children_cap * 2u;
        ob_smeta_child_t *next =
            (ob_smeta_child_t *)realloc(m->children, ncap * sizeof(ob_smeta_child_t));
        if (next == NULL) {
            smeta_free(child);
            return false;
        }
        m->children = next;
        m->children_cap = ncap;
    }
    m->children[m->children_len].field_num = fnum;
    m->children[m->children_len].child = child;
    m->children_len++;
    return true;
}

static bool smeta_merge_in_place(ob_smeta_t *dst, ob_smeta_t *src, uint32_t depth) {
    if (dst == NULL || src == NULL || depth > OB_MAX_NESTING_DEPTH) {
        return true;
    }
    if (src->type_name != NULL && src->type_name_len > 0) {
        char *copy = ob_strndup_mem(src->type_name, src->type_name_len);
        if (copy == NULL) {
            return false;
        }
        free(dst->type_name);
        dst->type_name = copy;
        dst->type_name_len = src->type_name_len;
    }
    for (size_t i = 0; i < src->fields_len; i++) {
        if (!smeta_set_field(dst, src->fields[i].field_num, src->fields[i].name,
                             src->fields[i].name_len)) {
            return false;
        }
    }
    if (depth + 2u <= OB_MAX_NESTING_DEPTH) {
        for (size_t i = 0; i < src->children_len; i++) {
            ob_smeta_t *c = src->children[i].child;
            src->children[i].child = NULL;
            if (c == NULL) {
                continue;
            }
            if (!smeta_set_child(dst, src->children[i].field_num, c, true, depth + 2u)) {
                return false;
            }
        }
    }
    return true;
}

static const ob_smeta_field_t *schema_chain_find_field(const ob_schema_chain_t *chain,
                                                       uint32_t fnum) {
    for (const ob_schema_chain_t *c = chain; c != NULL; c = c->parent) {
        if (c->local == NULL) {
            continue;
        }
        for (size_t i = 0; i < c->local->fields_len; i++) {
            if (c->local->fields[i].field_num == fnum) {
                return &c->local->fields[i];
            }
        }
    }
    return NULL;
}

static ob_schema_chain_t *schema_chain_child_of(const ob_schema_chain_t *chain, uint32_t fnum) {
    if (chain == NULL) {
        return NULL;
    }
    ob_schema_chain_t *p_child = schema_chain_child_of(chain->parent, fnum);
    if (chain->local != NULL) {
        for (size_t i = 0; i < chain->local->children_len; i++) {
            if (chain->local->children[i].field_num == fnum &&
                chain->local->children[i].child != NULL) {
                ob_schema_chain_t *node = (ob_schema_chain_t *)malloc(sizeof(ob_schema_chain_t));
                if (node == NULL) {
                    while (p_child != NULL) {
                        ob_schema_chain_t *nxt = (ob_schema_chain_t *)p_child->parent;
                        free(p_child);
                        p_child = nxt;
                    }
                    return NULL;
                }
                node->local = chain->local->children[i].child;
                node->parent = p_child;
                return node;
            }
        }
    }
    return p_child;
}

static void schema_chain_free(ob_schema_chain_t *chain) {
    while (chain != NULL) {
        ob_schema_chain_t *nxt = (ob_schema_chain_t *)chain->parent;
        free(chain);
        chain = nxt;
    }
}

static ob_status_t decode_smeta(const uint8_t *data, size_t len, uint32_t depth,
                                ob_decode_state_t *st, ob_smeta_t **out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    if (len > st->max_message_bytes) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    ob_smeta_t *meta = smeta_new();
    if (meta == NULL) {
        return OB_ERR_OUT_OF_MEMORY;
    }

    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        ob_status_t err = OB_OK;
        size_t tn = ob_varint_decode(data + pos, len - pos, &tag, &err);
        if (tn == 0) {
            smeta_free(meta);
            return err;
        }
        if ((tag >> 4) > OB_MAX_FIELD_NUM) {
            smeta_free(meta);
            return OB_ERR_INVALID_TAG;
        }
        pos += tn;
        uint32_t fnum = (uint32_t)(tag >> 4);
        uint8_t wt = (uint8_t)(tag & 0x0Fu);
        if (fnum == 0) {
            smeta_free(meta);
            return OB_ERR_FIELD0_INVALID;
        }
        if (fnum == 1u) {
            if (wt != OB_WIRE_STRING) {
                smeta_free(meta);
                return OB_ERR_FIELD0_INVALID;
            }
            const uint8_t *sp = NULL;
            size_t slen = 0;
            err = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
            if (err != OB_OK) {
                smeta_free(meta);
                return err;
            }
            char *copy = ob_strndup_mem((const char *)sp, slen);
            if (copy == NULL) {
                smeta_free(meta);
                return OB_ERR_OUT_OF_MEMORY;
            }
            free(meta->type_name);
            meta->type_name = copy;
            meta->type_name_len = slen;
        } else if (fnum == 2u) {
            if (wt != OB_WIRE_MAP) {
                smeta_free(meta);
                return OB_ERR_FIELD0_INVALID;
            }
            if (depth + 1u > st->max_depth) {
                smeta_free(meta);
                return OB_ERR_DEPTH_EXCEEDED;
            }
            const uint8_t *body = NULL;
            size_t body_len = 0;
            err = ob_read_len_slice(data, len, pos, 3u, &body, &body_len, &pos);
            if (err != OB_OK) {
                smeta_free(meta);
                return err;
            }
            ob_map_hdr_t mh;
            if (!ob_parse_map_header(body, body_len, &mh) || mh.key_wt != OB_WIRE_UINT ||
                mh.val_wt != OB_WIRE_STRING) {
                smeta_free(meta);
                return OB_ERR_FIELD0_INVALID;
            }
            if (!ob_charge_elements(st, mh.count)) {
                smeta_free(meta);
                return OB_ERR_LIMIT_EXCEEDED;
            }
            size_t p = mh.body_pos;
            for (size_t i = 0; i < mh.count; i++) {
                uint64_t k = 0;
                size_t kn = ob_varint_decode(body + p, body_len - p, &k, &err);
                if (kn == 0) {
                    smeta_free(meta);
                    return err;
                }
                if (k == 0 || k > OB_MAX_FIELD_NUM) {
                    smeta_free(meta);
                    return OB_ERR_FIELD0_INVALID;
                }
                p += kn;
                const uint8_t *sp = NULL;
                size_t slen = 0;
                err = ob_read_str_slice(body, body_len, p, &sp, &slen, &p);
                if (err != OB_OK) {
                    smeta_free(meta);
                    return err;
                }
                if (!smeta_set_field(meta, (uint32_t)k, (const char *)sp, slen)) {
                    smeta_free(meta);
                    return OB_ERR_OUT_OF_MEMORY;
                }
            }
            if (p != body_len) {
                smeta_free(meta);
                return OB_ERR_TRAILING_BYTES;
            }
        } else if (fnum == 3u) {
            if (wt != OB_WIRE_MAP) {
                smeta_free(meta);
                return OB_ERR_FIELD0_INVALID;
            }
            if (depth + 1u > st->max_depth) {
                smeta_free(meta);
                return OB_ERR_DEPTH_EXCEEDED;
            }
            const uint8_t *body = NULL;
            size_t body_len = 0;
            err = ob_read_len_slice(data, len, pos, 3u, &body, &body_len, &pos);
            if (err != OB_OK) {
                smeta_free(meta);
                return err;
            }
            ob_map_hdr_t mh;
            if (!ob_parse_map_header(body, body_len, &mh) || mh.key_wt != OB_WIRE_UINT ||
                mh.val_wt != OB_WIRE_SUBMSG) {
                smeta_free(meta);
                return OB_ERR_FIELD0_INVALID;
            }
            if (!ob_charge_elements(st, mh.count)) {
                smeta_free(meta);
                return OB_ERR_LIMIT_EXCEEDED;
            }
            /* Duplicate keys within a single WireMap replace; across maps merge */
            ob_smeta_t *map_tmp = smeta_new();
            if (map_tmp == NULL) {
                smeta_free(meta);
                return OB_ERR_OUT_OF_MEMORY;
            }
            size_t p = mh.body_pos;
            for (size_t i = 0; i < mh.count; i++) {
                uint64_t k = 0;
                size_t kn = ob_varint_decode(body + p, body_len - p, &k, &err);
                if (kn == 0) {
                    smeta_free(map_tmp);
                    smeta_free(meta);
                    return err;
                }
                if (k == 0 || k > OB_MAX_FIELD_NUM) {
                    smeta_free(map_tmp);
                    smeta_free(meta);
                    return OB_ERR_FIELD0_INVALID;
                }
                p += kn;
                const uint8_t *cptr = NULL;
                size_t clen = 0;
                err = ob_read_len_slice(body, body_len, p, 0, &cptr, &clen, &p);
                if (err != OB_OK) {
                    smeta_free(map_tmp);
                    smeta_free(meta);
                    return err;
                }
                ob_smeta_t *child_m = NULL;
                err = decode_smeta(cptr, clen, depth + 2u, st, &child_m);
                if (err != OB_OK) {
                    smeta_free(map_tmp);
                    smeta_free(meta);
                    return err;
                }
                if (!smeta_set_child(map_tmp, (uint32_t)k, child_m, false, depth + 2u)) {
                    smeta_free(map_tmp);
                    smeta_free(meta);
                    return OB_ERR_OUT_OF_MEMORY;
                }
            }
            if (p != body_len) {
                smeta_free(map_tmp);
                smeta_free(meta);
                return OB_ERR_TRAILING_BYTES;
            }
            for (size_t i = 0; i < map_tmp->children_len; i++) {
                ob_smeta_t *cm = map_tmp->children[i].child;
                map_tmp->children[i].child = NULL;
                if (!smeta_set_child(meta, map_tmp->children[i].field_num, cm, true, depth + 2u)) {
                    smeta_free(map_tmp);
                    smeta_free(meta);
                    return OB_ERR_OUT_OF_MEMORY;
                }
            }
            smeta_free(map_tmp);
        } else {
            err = ob_validate_value(data, len, pos, wt, depth, st, &pos);
            if (err != OB_OK) {
                smeta_free(meta);
                return err;
            }
        }
    }
    *out = meta;
    return OB_OK;
}

/* =========================================================================
 * Blind Shape Consistency Checking
 * ========================================================================= */

typedef struct ob_shape ob_shape_t;
struct ob_shape {
    uint8_t wt;
    uint8_t key_wt;
    bool any_map;
    ob_shape_t *elem;
};

static ob_shape_t *shape_new(uint8_t wt, uint8_t key_wt, bool any_map, ob_shape_t *elem) {
    ob_shape_t *s = (ob_shape_t *)malloc(sizeof(ob_shape_t));
    if (s == NULL) {
        return NULL;
    }
    s->wt = wt;
    s->key_wt = key_wt;
    s->any_map = any_map;
    s->elem = elem;
    return s;
}

static void shape_free(ob_shape_t *s) {
    while (s != NULL) {
        ob_shape_t *next = s->elem;
        free(s);
        s = next;
    }
}

static ob_shape_t *shape_clone(const ob_shape_t *s) {
    if (s == NULL) {
        return NULL;
    }
    ob_shape_t *child = shape_clone(s->elem);
    if (s->elem != NULL && child == NULL) {
        return NULL;
    }
    ob_shape_t *copy = shape_new(s->wt, s->key_wt, s->any_map, child);
    if (copy == NULL) {
        shape_free(child);
    }
    return copy;
}

static bool shape_unify(const ob_shape_t *a, const ob_shape_t *b, ob_shape_t **out) {
    if (a == NULL) {
        *out = shape_clone(b);
        return b == NULL || *out != NULL;
    }
    if (b == NULL) {
        *out = shape_clone(a);
        return *out != NULL;
    }
    if (a->wt != b->wt) {
        return false;
    }
    if (a->wt == OB_WIRE_MAP) {
        if (a->any_map) {
            *out = shape_clone(b);
            return *out != NULL;
        }
        if (b->any_map) {
            *out = shape_clone(a);
            return *out != NULL;
        }
        if (a->key_wt != b->key_wt) {
            return false;
        }
    }
    if (a->wt != OB_WIRE_ARRAY && a->wt != OB_WIRE_MAP) {
        *out = shape_new(a->wt, 0, false, NULL);
        return *out != NULL;
    }
    ob_shape_t *u = NULL;
    if (!shape_unify(a->elem, b->elem, &u)) {
        return false;
    }
    *out = shape_new(a->wt, a->key_wt, false, u);
    if (*out == NULL) {
        shape_free(u);
        return false;
    }
    return true;
}

static ob_status_t parse_container_shape(const uint8_t *data, size_t len, size_t pos, uint8_t wt,
                                         uint32_t depth, ob_decode_state_t *st, ob_shape_t **out,
                                         size_t *next_pos) {
    if (depth + 1u > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    if (wt == OB_WIRE_ARRAY) {
        const uint8_t *body = NULL;
        size_t body_len = 0;
        ob_status_t err = ob_read_len_slice(data, len, pos, 2u, &body, &body_len, next_pos);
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
        if (ah.elem_wt != OB_WIRE_ARRAY && ah.elem_wt != OB_WIRE_MAP) {
            ob_shape_t *leaf = shape_new(ah.elem_wt, 0, false, NULL);
            if (leaf == NULL) {
                return OB_ERR_OUT_OF_MEMORY;
            }
            *out = shape_new(OB_WIRE_ARRAY, 0, false, leaf);
            if (*out == NULL) {
                shape_free(leaf);
                return OB_ERR_OUT_OF_MEMORY;
            }
            return OB_OK;
        }
        if (ah.count == 0) {
            ob_shape_t *inner = shape_new(ah.elem_wt, 0, ah.elem_wt == OB_WIRE_MAP, NULL);
            if (inner == NULL) {
                return OB_ERR_OUT_OF_MEMORY;
            }
            *out = shape_new(OB_WIRE_ARRAY, 0, false, inner);
            if (*out == NULL) {
                shape_free(inner);
                return OB_ERR_OUT_OF_MEMORY;
            }
            return OB_OK;
        }
        ob_shape_t *merged = NULL;
        size_t p = ah.body_pos;
        for (size_t i = 0; i < ah.count; i++) {
            ob_shape_t *elem_s = NULL;
            err = parse_container_shape(body, body_len, p, ah.elem_wt, depth + 1u, st, &elem_s, &p);
            if (err != OB_OK) {
                shape_free(merged);
                return err;
            }
            ob_shape_t *unified = NULL;
            if (!shape_unify(merged, elem_s, &unified)) {
                shape_free(merged);
                shape_free(elem_s);
                return OB_ERR_SHAPE_MISMATCH;
            }
            shape_free(merged);
            shape_free(elem_s);
            merged = unified;
        }
        if (p != body_len) {
            shape_free(merged);
            return OB_ERR_TRAILING_BYTES;
        }
        *out = shape_new(OB_WIRE_ARRAY, 0, false, merged);
        if (*out == NULL) {
            shape_free(merged);
            return OB_ERR_OUT_OF_MEMORY;
        }
        return OB_OK;
    }

    const uint8_t *body = NULL;
    size_t body_len = 0;
    ob_status_t err = ob_read_len_slice(data, len, pos, 3u, &body, &body_len, next_pos);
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
    if (mh.val_wt != OB_WIRE_ARRAY && mh.val_wt != OB_WIRE_MAP) {
        ob_shape_t *leaf = shape_new(mh.val_wt, 0, false, NULL);
        if (leaf == NULL) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        *out = shape_new(OB_WIRE_MAP, mh.key_wt, false, leaf);
        if (*out == NULL) {
            shape_free(leaf);
            return OB_ERR_OUT_OF_MEMORY;
        }
        return OB_OK;
    }
    if (mh.count == 0) {
        ob_shape_t *inner = shape_new(mh.val_wt, 0, mh.val_wt == OB_WIRE_MAP, NULL);
        if (inner == NULL) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        *out = shape_new(OB_WIRE_MAP, mh.key_wt, false, inner);
        if (*out == NULL) {
            shape_free(inner);
            return OB_ERR_OUT_OF_MEMORY;
        }
        return OB_OK;
    }
    ob_shape_t *merged = NULL;
    size_t p = mh.body_pos;
    for (size_t i = 0; i < mh.count; i++) {
        if (mh.key_wt == OB_WIRE_BOOL_FALSE) {
            if (p >= body_len) {
                shape_free(merged);
                return OB_ERR_TRUNCATED;
            }
            if (body[p] > 1u) {
                shape_free(merged);
                return OB_ERR_INVALID_BOOL;
            }
            p += 1u;
        } else {
            err = ob_validate_value(body, body_len, p, mh.key_wt, depth + 1u, st, &p);
            if (err != OB_OK) {
                shape_free(merged);
                return err;
            }
        }
        ob_shape_t *val_s = NULL;
        err = parse_container_shape(body, body_len, p, mh.val_wt, depth + 1u, st, &val_s, &p);
        if (err != OB_OK) {
            shape_free(merged);
            return err;
        }
        ob_shape_t *unified = NULL;
        if (!shape_unify(merged, val_s, &unified)) {
            shape_free(merged);
            shape_free(val_s);
            return OB_ERR_SHAPE_MISMATCH;
        }
        shape_free(merged);
        shape_free(val_s);
        merged = unified;
    }
    if (p != body_len) {
        shape_free(merged);
        return OB_ERR_TRAILING_BYTES;
    }
    *out = shape_new(OB_WIRE_MAP, mh.key_wt, false, merged);
    if (*out == NULL) {
        shape_free(merged);
        return OB_ERR_OUT_OF_MEMORY;
    }
    return OB_OK;
}

static ob_status_t field_shape(const uint8_t *data, size_t len, size_t pos, uint8_t wt,
                               uint32_t depth, const ob_decode_state_t *st, ob_shape_t **out) {
    if (wt == OB_WIRE_BOOL_TRUE) {
        wt = OB_WIRE_BOOL_FALSE;
    }
    if (wt != OB_WIRE_ARRAY && wt != OB_WIRE_MAP) {
        *out = shape_new(wt, 0, false, NULL);
        return (*out != NULL) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    }
    ob_decode_state_t shape_st = *st;
    size_t dummy = 0;
    return parse_container_shape(data, len, pos, wt, depth, &shape_st, out, &dummy);
}

/* =========================================================================
 * Recursive Blind Value Tree
 * ========================================================================= */

typedef enum ob_bkind {
    OB_BK_NULL = 0,
    OB_BK_BOOL,
    OB_BK_UINT,
    OB_BK_INT,
    OB_BK_FLOAT32,
    OB_BK_FLOAT64,
    OB_BK_STRING,
    OB_BK_BYTES,
    OB_BK_ARRAY,
    OB_BK_OBJECT
} ob_bkind_t;

typedef struct ob_bval ob_bval_t;
typedef struct ob_bentry ob_bentry_t;

typedef struct ob_bobj {
    ob_bentry_t *entries;
    size_t len;
    size_t cap;
} ob_bobj_t;

typedef struct ob_barr {
    ob_bval_t *items;
    size_t len;
    size_t cap;
} ob_barr_t;

struct ob_bval {
    ob_bkind_t kind;
    union {
        bool b;
        uint64_t u;
        int64_t i;
        float f32;
        double f64;
        struct {
            char *ptr;
            size_t len;
        } str;
        struct {
            uint8_t *ptr;
            size_t len;
        } bytes;
        ob_barr_t arr;
        ob_bobj_t obj;
    } v;
};

struct ob_bentry {
    char *key;
    size_t key_len;
    ob_bval_t val;
};

static void bval_free(ob_bval_t *v);

static void bobj_free(ob_bobj_t *o) {
    for (size_t i = 0; i < o->len; i++) {
        free(o->entries[i].key);
        bval_free(&o->entries[i].val);
    }
    free(o->entries);
    o->entries = NULL;
    o->len = 0;
    o->cap = 0;
}

static void bval_free(ob_bval_t *v) {
    switch (v->kind) {
    case OB_BK_STRING:
        free(v->v.str.ptr);
        break;
    case OB_BK_BYTES:
        free(v->v.bytes.ptr);
        break;
    case OB_BK_ARRAY:
        for (size_t i = 0; i < v->v.arr.len; i++) {
            bval_free(&v->v.arr.items[i]);
        }
        free(v->v.arr.items);
        break;
    case OB_BK_OBJECT:
        bobj_free(&v->v.obj);
        break;
    default:
        break;
    }
    v->kind = OB_BK_NULL;
}

static ob_bval_t *bobj_find(ob_bobj_t *o, const char *key, size_t key_len) {
    for (size_t i = 0; i < o->len; i++) {
        if (o->entries[i].key_len == key_len &&
            (key_len == 0 || memcmp(o->entries[i].key, key, key_len) == 0)) {
            return &o->entries[i].val;
        }
    }
    return NULL;
}

static bool bobj_set(ob_bobj_t *o, const char *key, size_t key_len, ob_bval_t val) {
    ob_bval_t *existing = bobj_find(o, key, key_len);
    if (existing != NULL) {
        bval_free(existing);
        *existing = val;
        return true;
    }
    if (o->len == o->cap) {
        size_t ncap = o->cap == 0 ? 8u : o->cap * 2u;
        ob_bentry_t *next = (ob_bentry_t *)realloc(o->entries, ncap * sizeof(ob_bentry_t));
        if (next == NULL) {
            bval_free(&val);
            return false;
        }
        o->entries = next;
        o->cap = ncap;
    }
    char *kcopy = ob_strndup_mem(key, key_len);
    if (kcopy == NULL) {
        bval_free(&val);
        return false;
    }
    o->entries[o->len].key = kcopy;
    o->entries[o->len].key_len = key_len;
    o->entries[o->len].val = val;
    o->len++;
    return true;
}

static bool barr_push(ob_barr_t *a, ob_bval_t val) {
    if (a->len == a->cap) {
        size_t ncap = a->cap == 0 ? 8u : a->cap * 2u;
        ob_bval_t *next = (ob_bval_t *)realloc(a->items, ncap * sizeof(ob_bval_t));
        if (next == NULL) {
            bval_free(&val);
            return false;
        }
        a->items = next;
        a->cap = ncap;
    }
    a->items[a->len++] = val;
    return true;
}

/* =========================================================================
 * Blind Wire Decoding
 * ========================================================================= */

static ob_status_t decode_blind_msg(const uint8_t *data, size_t len,
                                    const ob_schema_chain_t *inherited, uint32_t depth,
                                    ob_decode_state_t *st, ob_bobj_t *out);
static ob_status_t decode_array_body_blind(ob_barr_t *dst, const uint8_t *body, size_t body_len,
                                           const ob_schema_chain_t *child_schema, uint32_t depth,
                                           ob_decode_state_t *st);
static ob_status_t decode_map_body_blind(ob_bobj_t *dst, const uint8_t *body, size_t body_len,
                                         const ob_schema_chain_t *child_schema, uint32_t depth,
                                         ob_decode_state_t *st);

static ob_status_t decode_map_key_blind(const uint8_t *body, size_t body_len, size_t p,
                                        uint8_t key_wt, char **key_out, size_t *key_len_out,
                                        size_t *next_p) {
    char numbuf[48];
    int n = 0;
    switch (key_wt) {
    case OB_WIRE_STRING: {
        const uint8_t *sp = NULL;
        size_t slen = 0;
        ob_status_t err = ob_read_str_slice(body, body_len, p, &sp, &slen, next_p);
        if (err != OB_OK) {
            return err;
        }
        *key_out = ob_strndup_mem((const char *)sp, slen);
        if (*key_out == NULL) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        *key_len_out = slen;
        return OB_OK;
    }
    case OB_WIRE_UINT: {
        uint64_t v = 0;
        ob_status_t err = OB_OK;
        size_t vn = ob_varint_decode(body + p, body_len - p, &v, &err);
        if (vn == 0) {
            return err;
        }
        *next_p = p + vn;
        n = snprintf(numbuf, sizeof(numbuf), "%" PRIu64, v);
        break;
    }
    case OB_WIRE_SINT: {
        uint64_t v = 0;
        ob_status_t err = OB_OK;
        size_t vn = ob_varint_decode(body + p, body_len - p, &v, &err);
        if (vn == 0) {
            return err;
        }
        *next_p = p + vn;
        n = snprintf(numbuf, sizeof(numbuf), "%" PRId64, ob_zigzag_decode(v));
        break;
    }
    case OB_WIRE_FIXED32: {
        if (body_len - p < 4u) {
            return OB_ERR_TRUNCATED;
        }
        *next_p = p + 4u;
        n = snprintf(numbuf, sizeof(numbuf), "%" PRIu32, ob_read_u32_le(body + p));
        break;
    }
    case OB_WIRE_SFIXED32: {
        if (body_len - p < 4u) {
            return OB_ERR_TRUNCATED;
        }
        *next_p = p + 4u;
        n = snprintf(numbuf, sizeof(numbuf), "%" PRId32, (int32_t)ob_read_u32_le(body + p));
        break;
    }
    case OB_WIRE_FIXED64: {
        if (body_len - p < 8u) {
            return OB_ERR_TRUNCATED;
        }
        *next_p = p + 8u;
        n = snprintf(numbuf, sizeof(numbuf), "%" PRIu64, ob_read_u64_le(body + p));
        break;
    }
    case OB_WIRE_SFIXED64: {
        if (body_len - p < 8u) {
            return OB_ERR_TRUNCATED;
        }
        *next_p = p + 8u;
        n = snprintf(numbuf, sizeof(numbuf), "%" PRId64, (int64_t)ob_read_u64_le(body + p));
        break;
    }
    case OB_WIRE_BOOL_FALSE: {
        if (p >= body_len) {
            return OB_ERR_TRUNCATED;
        }
        if (body[p] > 1u) {
            return OB_ERR_INVALID_BOOL;
        }
        *next_p = p + 1u;
        const char *bs = body[p] == 1u ? "true" : "false";
        *key_len_out = strlen(bs);
        *key_out = ob_strndup_mem(bs, *key_len_out);
        return (*key_out != NULL) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    }
    default:
        return OB_ERR_INVALID_CONTAINER;
    }
    if (n < 0) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    *key_len_out = (size_t)n;
    *key_out = ob_strndup_mem(numbuf, (size_t)n);
    return (*key_out != NULL) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
}

static ob_status_t decode_container_val_blind(const uint8_t *body, size_t body_len, size_t p,
                                              uint8_t val_wt, const ob_schema_chain_t *child_schema,
                                              uint32_t depth, ob_decode_state_t *st, ob_bval_t *out,
                                              size_t *next_p) {
    memset(out, 0, sizeof(*out));
    switch (val_wt) {
    case OB_WIRE_UINT: {
        uint64_t v = 0;
        ob_status_t err = OB_OK;
        size_t vn = ob_varint_decode(body + p, body_len - p, &v, &err);
        if (vn == 0) {
            return err;
        }
        out->kind = OB_BK_UINT;
        out->v.u = v;
        *next_p = p + vn;
        return OB_OK;
    }
    case OB_WIRE_SINT: {
        uint64_t v = 0;
        ob_status_t err = OB_OK;
        size_t vn = ob_varint_decode(body + p, body_len - p, &v, &err);
        if (vn == 0) {
            return err;
        }
        out->kind = OB_BK_INT;
        out->v.i = ob_zigzag_decode(v);
        *next_p = p + vn;
        return OB_OK;
    }
    case OB_WIRE_BOOL_FALSE: {
        if (p >= body_len) {
            return OB_ERR_TRUNCATED;
        }
        if (body[p] > 1u) {
            return OB_ERR_INVALID_BOOL;
        }
        out->kind = OB_BK_BOOL;
        out->v.b = (body[p] == 1u);
        *next_p = p + 1u;
        return OB_OK;
    }
    case OB_WIRE_FIXED32: {
        if (body_len - p < 4u) {
            return OB_ERR_TRUNCATED;
        }
        out->kind = OB_BK_UINT;
        out->v.u = (uint64_t)ob_read_u32_le(body + p);
        *next_p = p + 4u;
        return OB_OK;
    }
    case OB_WIRE_SFIXED32: {
        if (body_len - p < 4u) {
            return OB_ERR_TRUNCATED;
        }
        out->kind = OB_BK_INT;
        out->v.i = (int64_t)(int32_t)ob_read_u32_le(body + p);
        *next_p = p + 4u;
        return OB_OK;
    }
    case OB_WIRE_FLOAT32: {
        if (body_len - p < 4u) {
            return OB_ERR_TRUNCATED;
        }
        out->kind = OB_BK_FLOAT32;
        out->v.f32 = ob_bits_to_f32(ob_read_u32_le(body + p));
        *next_p = p + 4u;
        return OB_OK;
    }
    case OB_WIRE_FIXED64: {
        if (body_len - p < 8u) {
            return OB_ERR_TRUNCATED;
        }
        out->kind = OB_BK_UINT;
        out->v.u = ob_read_u64_le(body + p);
        *next_p = p + 8u;
        return OB_OK;
    }
    case OB_WIRE_SFIXED64: {
        if (body_len - p < 8u) {
            return OB_ERR_TRUNCATED;
        }
        out->kind = OB_BK_INT;
        out->v.i = (int64_t)ob_read_u64_le(body + p);
        *next_p = p + 8u;
        return OB_OK;
    }
    case OB_WIRE_FLOAT64: {
        if (body_len - p < 8u) {
            return OB_ERR_TRUNCATED;
        }
        out->kind = OB_BK_FLOAT64;
        out->v.f64 = ob_bits_to_f64(ob_read_u64_le(body + p));
        *next_p = p + 8u;
        return OB_OK;
    }
    case OB_WIRE_STRING: {
        const uint8_t *sp = NULL;
        size_t slen = 0;
        ob_status_t err = ob_read_str_slice(body, body_len, p, &sp, &slen, next_p);
        if (err != OB_OK) {
            return err;
        }
        char *copy = ob_strndup_mem((const char *)sp, slen);
        if (copy == NULL) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        out->kind = OB_BK_STRING;
        out->v.str.ptr = copy;
        out->v.str.len = slen;
        return OB_OK;
    }
    case OB_WIRE_BYTES: {
        const uint8_t *bp = NULL;
        size_t blen = 0;
        ob_status_t err = ob_read_len_slice(body, body_len, p, 0, &bp, &blen, next_p);
        if (err != OB_OK) {
            return err;
        }
        uint8_t *copy = NULL;
        if (blen > 0) {
            copy = (uint8_t *)malloc(blen);
            if (copy == NULL) {
                return OB_ERR_OUT_OF_MEMORY;
            }
            memcpy(copy, bp, blen);
        }
        out->kind = OB_BK_BYTES;
        out->v.bytes.ptr = copy;
        out->v.bytes.len = blen;
        return OB_OK;
    }
    case OB_WIRE_SUBMSG: {
        const uint8_t *sub = NULL;
        size_t sub_len = 0;
        ob_status_t err = ob_read_len_slice(body, body_len, p, 0, &sub, &sub_len, next_p);
        if (err != OB_OK) {
            return err;
        }
        out->kind = OB_BK_OBJECT;
        err = decode_blind_msg(sub, sub_len, child_schema, depth + 1u, st, &out->v.obj);
        if (err != OB_OK) {
            bval_free(out);
            return err;
        }
        return OB_OK;
    }
    case OB_WIRE_ARRAY: {
        const uint8_t *ab = NULL;
        size_t ab_len = 0;
        ob_status_t err = ob_read_len_slice(body, body_len, p, 2u, &ab, &ab_len, next_p);
        if (err != OB_OK) {
            return err;
        }
        out->kind = OB_BK_ARRAY;
        err = decode_array_body_blind(&out->v.arr, ab, ab_len, child_schema, depth + 1u, st);
        if (err != OB_OK) {
            bval_free(out);
            return err;
        }
        return OB_OK;
    }
    case OB_WIRE_MAP: {
        const uint8_t *mb = NULL;
        size_t mb_len = 0;
        ob_status_t err = ob_read_len_slice(body, body_len, p, 3u, &mb, &mb_len, next_p);
        if (err != OB_OK) {
            return err;
        }
        out->kind = OB_BK_OBJECT;
        err = decode_map_body_blind(&out->v.obj, mb, mb_len, child_schema, depth + 1u, st);
        if (err != OB_OK) {
            bval_free(out);
            return err;
        }
        return OB_OK;
    }
    case OB_WIRE_EXTENDED:
        return OB_ERR_WIRE_EXTENDED;
    default:
        return OB_ERR_INVALID_CONTAINER;
    }
}

static ob_status_t decode_array_body_blind(ob_barr_t *dst, const uint8_t *body, size_t body_len,
                                           const ob_schema_chain_t *child_schema, uint32_t depth,
                                           ob_decode_state_t *st) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    ob_array_hdr_t ah;
    if (!ob_parse_array_header(body, body_len, &ah)) {
        return OB_ERR_INVALID_CONTAINER;
    }
    if (!ob_charge_elements(st, ah.count)) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    size_t p = ah.body_pos;
    if (ah.elem_wt == OB_WIRE_EXTENDED) {
        if (ah.count > 0) {
            return OB_ERR_WIRE_EXTENDED;
        }
        return (p == body_len) ? OB_OK : OB_ERR_TRAILING_BYTES;
    }
    for (size_t i = 0; i < ah.count; i++) {
        ob_bval_t elem;
        ob_status_t err = decode_container_val_blind(body, body_len, p, ah.elem_wt, child_schema,
                                                     depth, st, &elem, &p);
        if (err != OB_OK) {
            return err;
        }
        if (!barr_push(dst, elem)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    if (p != body_len) {
        return OB_ERR_TRAILING_BYTES;
    }
    return OB_OK;
}

static ob_status_t decode_map_body_blind(ob_bobj_t *dst, const uint8_t *body, size_t body_len,
                                         const ob_schema_chain_t *child_schema, uint32_t depth,
                                         ob_decode_state_t *st) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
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
        char *key = NULL;
        size_t key_len = 0;
        ob_status_t err = decode_map_key_blind(body, body_len, p, mh.key_wt, &key, &key_len, &p);
        if (err != OB_OK) {
            return err;
        }
        ob_bval_t val;
        err = decode_container_val_blind(body, body_len, p, mh.val_wt, child_schema, depth, st,
                                         &val, &p);
        if (err != OB_OK) {
            free(key);
            return err;
        }
        bool ok = bobj_set(dst, key, key_len, val);
        free(key);
        if (!ok) {
            return OB_ERR_OUT_OF_MEMORY;
        }
    }
    if (p != body_len) {
        return OB_ERR_TRAILING_BYTES;
    }
    return OB_OK;
}

typedef struct ob_field_track {
    uint32_t field_num;
    ob_shape_t *shape;
    char *name;
    size_t name_len;
    const uint8_t *sub_first;
    size_t sub_first_len;
    ob_buf_t sub_merged;
    size_t sub_count;
} ob_field_track_t;

static void tracks_free(ob_field_track_t *tracks, size_t len) {
    for (size_t i = 0; i < len; i++) {
        shape_free(tracks[i].shape);
        free(tracks[i].name);
        ob_buf_free(&tracks[i].sub_merged);
    }
    free(tracks);
}

static ob_status_t decode_blind_msg(const uint8_t *data, size_t len,
                                    const ob_schema_chain_t *inherited, uint32_t depth,
                                    ob_decode_state_t *st, ob_bobj_t *out) {
    if (depth > st->max_depth) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    if (len > st->max_message_bytes) {
        return OB_ERR_LIMIT_EXCEEDED;
    }
    if (len == 0) {
        return OB_OK;
    }

    /* Pass 1: Pre-scan all Field #0 SchemaMeta blocks (including trailing ones). */
    ob_smeta_t *local_meta = NULL;
    for (size_t scan = 0; scan < len;) {
        uint64_t tag = 0;
        ob_status_t err = OB_OK;
        size_t tn = ob_varint_decode(data + scan, len - scan, &tag, &err);
        if (tn == 0) {
            smeta_free(local_meta);
            return err;
        }
        if ((tag >> 4) > OB_MAX_FIELD_NUM) {
            smeta_free(local_meta);
            return OB_ERR_INVALID_TAG;
        }
        scan += tn;
        uint32_t fnum = (uint32_t)(tag >> 4);
        uint8_t wt = (uint8_t)(tag & 0x0Fu);
        if (fnum == 0) {
            if (wt != OB_WIRE_SUBMSG) {
                smeta_free(local_meta);
                return OB_ERR_FIELD0_INVALID;
            }
            const uint8_t *f0_ptr = NULL;
            size_t f0_len = 0;
            err = ob_read_len_slice(data, len, scan, 0, &f0_ptr, &f0_len, &scan);
            if (err != OB_OK) {
                smeta_free(local_meta);
                return err;
            }
            ob_smeta_t *m = NULL;
            err = decode_smeta(f0_ptr, f0_len, depth + 1u, st, &m);
            if (err != OB_OK) {
                smeta_free(local_meta);
                return err;
            }
            if (local_meta == NULL) {
                local_meta = m;
            } else {
                bool ok = smeta_merge_in_place(local_meta, m, 1u);
                smeta_free(m);
                if (!ok) {
                    smeta_free(local_meta);
                    return OB_ERR_OUT_OF_MEMORY;
                }
            }
        } else {
            err = ob_skip_value_fast(data, len, scan, wt, &scan);
            if (err != OB_OK) {
                smeta_free(local_meta);
                return err;
            }
        }
    }

    ob_schema_chain_t local_chain;
    const ob_schema_chain_t *active_schema = inherited;
    if (local_meta != NULL) {
        local_chain.local = local_meta;
        local_chain.parent = inherited;
        active_schema = &local_chain;
    }

    ob_field_track_t *tracks = NULL;
    size_t tracks_len = 0;
    size_t tracks_cap = 0;
    ob_status_t status = OB_OK;

    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        size_t tn = ob_varint_decode(data + pos, len - pos, &tag, &status);
        if (tn == 0) {
            goto cleanup;
        }
        pos += tn;
        uint32_t fnum = (uint32_t)(tag >> 4);
        uint8_t wt = (uint8_t)(tag & 0x0Fu);

        if (fnum == 0) {
            const uint8_t *dummy = NULL;
            size_t dlen = 0;
            status = ob_read_len_slice(data, len, pos, 0, &dummy, &dlen, &pos);
            if (status != OB_OK) {
                goto cleanup;
            }
            continue;
        }

        char fallback_name[32];
        const char *name = NULL;
        size_t name_len = 0;
        const ob_smeta_field_t *sf = schema_chain_find_field(active_schema, fnum);
        if (sf != NULL && sf->name_len > 0) {
            name = sf->name;
            name_len = sf->name_len;
        } else {
            int n = snprintf(fallback_name, sizeof(fallback_name), "field_%" PRIu32, fnum);
            name = fallback_name;
            name_len = (size_t)n;
        }

        /* Locate or create field track, checking name collision across distinct field numbers. */
        ob_field_track_t *tr = NULL;
        for (size_t i = 0; i < tracks_len; i++) {
            if (tracks[i].field_num == fnum) {
                tr = &tracks[i];
            } else if (tracks[i].name_len == name_len &&
                       memcmp(tracks[i].name, name, name_len) == 0) {
                status = OB_ERR_NAME_COLLISION;
                goto cleanup;
            }
        }

        ob_shape_t *sh = NULL;
        status = field_shape(data, len, pos, wt, depth, st, &sh);
        if (status != OB_OK) {
            goto cleanup;
        }

        if (tr == NULL) {
            if (tracks_len == tracks_cap) {
                size_t ncap = tracks_cap == 0 ? 8u : tracks_cap * 2u;
                ob_field_track_t *next =
                    (ob_field_track_t *)realloc(tracks, ncap * sizeof(ob_field_track_t));
                if (next == NULL) {
                    shape_free(sh);
                    status = OB_ERR_OUT_OF_MEMORY;
                    goto cleanup;
                }
                tracks = next;
                tracks_cap = ncap;
            }
            tr = &tracks[tracks_len++];
            memset(tr, 0, sizeof(*tr));
            tr->field_num = fnum;
            tr->shape = sh;
            tr->name = ob_strndup_mem(name, name_len);
            if (tr->name == NULL) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            tr->name_len = name_len;
        } else {
            ob_shape_t *unified = NULL;
            if (!shape_unify(tr->shape, sh, &unified)) {
                shape_free(sh);
                status = OB_ERR_SHAPE_MISMATCH;
                goto cleanup;
            }
            shape_free(tr->shape);
            shape_free(sh);
            tr->shape = unified;
        }

        ob_bval_t val;
        memset(&val, 0, sizeof(val));

        switch (wt) {
        case OB_WIRE_UINT: {
            uint64_t v = 0;
            size_t vn = ob_varint_decode(data + pos, len - pos, &v, &status);
            if (vn == 0) {
                goto cleanup;
            }
            pos += vn;
            val.kind = OB_BK_UINT;
            val.v.u = v;
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        }
        case OB_WIRE_SINT: {
            uint64_t v = 0;
            size_t vn = ob_varint_decode(data + pos, len - pos, &v, &status);
            if (vn == 0) {
                goto cleanup;
            }
            pos += vn;
            val.kind = OB_BK_INT;
            val.v.i = ob_zigzag_decode(v);
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        }
        case OB_WIRE_BOOL_FALSE:
        case OB_WIRE_BOOL_TRUE:
            val.kind = OB_BK_BOOL;
            val.v.b = (wt == OB_WIRE_BOOL_TRUE);
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        case OB_WIRE_FIXED32:
            if (len - pos < 4u) {
                status = OB_ERR_TRUNCATED;
                goto cleanup;
            }
            val.kind = OB_BK_UINT;
            val.v.u = (uint64_t)ob_read_u32_le(data + pos);
            pos += 4u;
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        case OB_WIRE_SFIXED32:
            if (len - pos < 4u) {
                status = OB_ERR_TRUNCATED;
                goto cleanup;
            }
            val.kind = OB_BK_INT;
            val.v.i = (int64_t)(int32_t)ob_read_u32_le(data + pos);
            pos += 4u;
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        case OB_WIRE_FLOAT32:
            if (len - pos < 4u) {
                status = OB_ERR_TRUNCATED;
                goto cleanup;
            }
            val.kind = OB_BK_FLOAT32;
            val.v.f32 = ob_bits_to_f32(ob_read_u32_le(data + pos));
            pos += 4u;
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        case OB_WIRE_FIXED64:
            if (len - pos < 8u) {
                status = OB_ERR_TRUNCATED;
                goto cleanup;
            }
            val.kind = OB_BK_UINT;
            val.v.u = ob_read_u64_le(data + pos);
            pos += 8u;
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        case OB_WIRE_SFIXED64:
            if (len - pos < 8u) {
                status = OB_ERR_TRUNCATED;
                goto cleanup;
            }
            val.kind = OB_BK_INT;
            val.v.i = (int64_t)ob_read_u64_le(data + pos);
            pos += 8u;
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        case OB_WIRE_FLOAT64:
            if (len - pos < 8u) {
                status = OB_ERR_TRUNCATED;
                goto cleanup;
            }
            val.kind = OB_BK_FLOAT64;
            val.v.f64 = ob_bits_to_f64(ob_read_u64_le(data + pos));
            pos += 8u;
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        case OB_WIRE_STRING: {
            const uint8_t *sp = NULL;
            size_t slen = 0;
            status = ob_read_str_slice(data, len, pos, &sp, &slen, &pos);
            if (status != OB_OK) {
                goto cleanup;
            }
            char *copy = ob_strndup_mem((const char *)sp, slen);
            if (copy == NULL) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            val.kind = OB_BK_STRING;
            val.v.str.ptr = copy;
            val.v.str.len = slen;
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        }
        case OB_WIRE_BYTES: {
            const uint8_t *bp = NULL;
            size_t blen = 0;
            status = ob_read_len_slice(data, len, pos, 0, &bp, &blen, &pos);
            if (status != OB_OK) {
                goto cleanup;
            }
            uint8_t *copy = NULL;
            if (blen > 0) {
                copy = (uint8_t *)malloc(blen);
                if (copy == NULL) {
                    status = OB_ERR_OUT_OF_MEMORY;
                    goto cleanup;
                }
                memcpy(copy, bp, blen);
            }
            val.kind = OB_BK_BYTES;
            val.v.bytes.ptr = copy;
            val.v.bytes.len = blen;
            if (!bobj_set(out, tr->name, tr->name_len, val)) {
                status = OB_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            break;
        }
        case OB_WIRE_SUBMSG: {
            const uint8_t *sub = NULL;
            size_t sub_len = 0;
            status = ob_read_len_slice(data, len, pos, 0, &sub, &sub_len, &pos);
            if (status != OB_OK) {
                goto cleanup;
            }
            if (sub_len > st->max_message_bytes) {
                status = OB_ERR_LIMIT_EXCEEDED;
                goto cleanup;
            }
            if (tr->sub_count == 0) {
                tr->sub_first = sub;
                tr->sub_first_len = sub_len;
                tr->sub_count = 1u;
            } else {
                ob_decode_state_t seg_st;
                ob_decode_state_init(&seg_st);
                if (tr->sub_count == 1u) {
                    status =
                        ob_validate_message(tr->sub_first, tr->sub_first_len, depth + 1u, &seg_st);
                    if (status != OB_OK) {
                        goto cleanup;
                    }
                    ob_buf_init(&tr->sub_merged);
                    if (!ob_buf_append(&tr->sub_merged, tr->sub_first, tr->sub_first_len)) {
                        status = OB_ERR_OUT_OF_MEMORY;
                        goto cleanup;
                    }
                }
                ob_decode_state_init(&seg_st);
                status = ob_validate_message(sub, sub_len, depth + 1u, &seg_st);
                if (status != OB_OK) {
                    goto cleanup;
                }
                if (sub_len > st->max_message_bytes - tr->sub_merged.len) {
                    status = OB_ERR_LIMIT_EXCEEDED;
                    goto cleanup;
                }
                if (!ob_buf_append(&tr->sub_merged, sub, sub_len)) {
                    status = OB_ERR_OUT_OF_MEMORY;
                    goto cleanup;
                }
                tr->sub_count++;
            }
            break;
        }
        case OB_WIRE_ARRAY: {
            const uint8_t *ab = NULL;
            size_t ab_len = 0;
            status = ob_read_len_slice(data, len, pos, 2u, &ab, &ab_len, &pos);
            if (status != OB_OK) {
                goto cleanup;
            }
            ob_schema_chain_t *c_schema = schema_chain_child_of(active_schema, fnum);
            ob_bval_t *existing = bobj_find(out, tr->name, tr->name_len);
            if (existing == NULL || existing->kind != OB_BK_ARRAY) {
                val.kind = OB_BK_ARRAY;
                status = decode_array_body_blind(&val.v.arr, ab, ab_len, c_schema, depth + 1u, st);
                schema_chain_free(c_schema);
                if (status != OB_OK) {
                    bval_free(&val);
                    goto cleanup;
                }
                if (!bobj_set(out, tr->name, tr->name_len, val)) {
                    status = OB_ERR_OUT_OF_MEMORY;
                    goto cleanup;
                }
            } else {
                status =
                    decode_array_body_blind(&existing->v.arr, ab, ab_len, c_schema, depth + 1u, st);
                schema_chain_free(c_schema);
                if (status != OB_OK) {
                    goto cleanup;
                }
            }
            break;
        }
        case OB_WIRE_MAP: {
            const uint8_t *mb = NULL;
            size_t mb_len = 0;
            status = ob_read_len_slice(data, len, pos, 3u, &mb, &mb_len, &pos);
            if (status != OB_OK) {
                goto cleanup;
            }
            ob_schema_chain_t *c_schema = schema_chain_child_of(active_schema, fnum);
            ob_bval_t *existing = bobj_find(out, tr->name, tr->name_len);
            if (existing == NULL || existing->kind != OB_BK_OBJECT) {
                val.kind = OB_BK_OBJECT;
                status = decode_map_body_blind(&val.v.obj, mb, mb_len, c_schema, depth + 1u, st);
                schema_chain_free(c_schema);
                if (status != OB_OK) {
                    bval_free(&val);
                    goto cleanup;
                }
                if (!bobj_set(out, tr->name, tr->name_len, val)) {
                    status = OB_ERR_OUT_OF_MEMORY;
                    goto cleanup;
                }
            } else {
                status =
                    decode_map_body_blind(&existing->v.obj, mb, mb_len, c_schema, depth + 1u, st);
                schema_chain_free(c_schema);
                if (status != OB_OK) {
                    goto cleanup;
                }
            }
            break;
        }
        case OB_WIRE_EXTENDED:
            status = OB_ERR_WIRE_EXTENDED;
            goto cleanup;
        default:
            status = OB_ERR_INVALID_TAG;
            goto cleanup;
        }
    }

    /* Decode accumulated submessages (including concatenated segments with Field #0). */
    for (size_t i = 0; i < tracks_len; i++) {
        if (tracks[i].sub_count == 0) {
            continue;
        }
        const uint8_t *sub_ptr =
            (tracks[i].sub_count == 1u) ? tracks[i].sub_first : tracks[i].sub_merged.data;
        size_t sub_len =
            (tracks[i].sub_count == 1u) ? tracks[i].sub_first_len : tracks[i].sub_merged.len;
        ob_schema_chain_t *c_schema = schema_chain_child_of(active_schema, tracks[i].field_num);
        ob_bval_t val;
        memset(&val, 0, sizeof(val));
        val.kind = OB_BK_OBJECT;
        status = decode_blind_msg(sub_ptr, sub_len, c_schema, depth + 1u, st, &val.v.obj);
        schema_chain_free(c_schema);
        if (status != OB_OK) {
            bval_free(&val);
            goto cleanup;
        }
        if (!bobj_set(out, tracks[i].name, tracks[i].name_len, val)) {
            status = OB_ERR_OUT_OF_MEMORY;
            goto cleanup;
        }
    }

cleanup:
    tracks_free(tracks, tracks_len);
    smeta_free(local_meta);
    return status;
}

/* =========================================================================
 * Canonical RFC 8259 JSON Serialization (Shortest IEEE-754 + UTF-8 Order)
 * ========================================================================= */

static bool append_json_escaped(ob_buf_t *out, const char *s, size_t len) {
    static const char kHex[] = "0123456789abcdef";
    if (!ob_buf_push(out, '"')) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"':
            if (!ob_buf_append(out, "\\\"", 2u)) {
                return false;
            }
            break;
        case '\\':
            if (!ob_buf_append(out, "\\\\", 2u)) {
                return false;
            }
            break;
        case '\b':
            if (!ob_buf_append(out, "\\b", 2u)) {
                return false;
            }
            break;
        case '\f':
            if (!ob_buf_append(out, "\\f", 2u)) {
                return false;
            }
            break;
        case '\n':
            if (!ob_buf_append(out, "\\n", 2u)) {
                return false;
            }
            break;
        case '\r':
            if (!ob_buf_append(out, "\\r", 2u)) {
                return false;
            }
            break;
        case '\t':
            if (!ob_buf_append(out, "\\t", 2u)) {
                return false;
            }
            break;
        default:
            if (c < 0x20u) {
                char esc[6] = {'\\', 'u', '0', '0', kHex[(c >> 4) & 0x0Fu], kHex[c & 0x0Fu]};
                if (!ob_buf_append(out, esc, 6u)) {
                    return false;
                }
            } else {
                if (!ob_buf_push(out, c)) {
                    return false;
                }
            }
            break;
        }
    }
    return ob_buf_push(out, '"');
}

static bool append_base64_json(ob_buf_t *out, const uint8_t *bytes, size_t len) {
    static const char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!ob_buf_push(out, '"')) {
        return false;
    }
    size_t i = 0;
    for (; i + 2u < len; i += 3u) {
        uint32_t n =
            ((uint32_t)bytes[i] << 16) | ((uint32_t)bytes[i + 1u] << 8) | (uint32_t)bytes[i + 2u];
        char q[4] = {kTab[(n >> 18) & 63u], kTab[(n >> 12) & 63u], kTab[(n >> 6) & 63u],
                     kTab[n & 63u]};
        if (!ob_buf_append(out, q, 4u)) {
            return false;
        }
    }
    size_t rem = len - i;
    if (rem == 1u) {
        uint32_t n = (uint32_t)bytes[i] << 16;
        char q[4] = {kTab[(n >> 18) & 63u], kTab[(n >> 12) & 63u], '=', '='};
        if (!ob_buf_append(out, q, 4u)) {
            return false;
        }
    } else if (rem == 2u) {
        uint32_t n = ((uint32_t)bytes[i] << 16) | ((uint32_t)bytes[i + 1u] << 8);
        char q[4] = {kTab[(n >> 18) & 63u], kTab[(n >> 12) & 63u], kTab[(n >> 6) & 63u], '='};
        if (!ob_buf_append(out, q, 4u)) {
            return false;
        }
    }
    return ob_buf_push(out, '"');
}

static bool format_shortest_decimal(ob_buf_t *out, const char *sci, bool neg) {
    /* sci is formatted as [-]d[.ddd]e[+-]exp */
    const char *p = sci;
    if (*p == '-') {
        p++;
    }
    char digits[32];
    size_t k = 0;
    while (*p != '\0' && *p != 'e' && *p != 'E') {
        if (*p >= '0' && *p <= '9' && k < sizeof(digits) - 1u) {
            digits[k++] = *p;
        }
        p++;
    }
    while (k > 1u && digits[k - 1u] == '0') {
        k--;
    }
    digits[k] = '\0';
    int exp10 = 0;
    if (*p == 'e' || *p == 'E') {
        exp10 = (int)strtol(p + 1, NULL, 10);
    }

    if (neg && !ob_buf_push(out, '-')) {
        return false;
    }

    if (exp10 >= -6 && exp10 < 21) {
        if (exp10 >= (int)k - 1) {
            if (!ob_buf_append(out, digits, k)) {
                return false;
            }
            for (int z = 0; z < exp10 - ((int)k - 1); z++) {
                if (!ob_buf_push(out, '0')) {
                    return false;
                }
            }
        } else if (exp10 >= 0) {
            size_t int_digits = (size_t)(exp10 + 1);
            if (!ob_buf_append(out, digits, int_digits) || !ob_buf_push(out, '.') ||
                !ob_buf_append(out, digits + int_digits, k - int_digits)) {
                return false;
            }
        } else {
            if (!ob_buf_append(out, "0.", 2u)) {
                return false;
            }
            for (int z = 0; z < -exp10 - 1; z++) {
                if (!ob_buf_push(out, '0')) {
                    return false;
                }
            }
            if (!ob_buf_append(out, digits, k)) {
                return false;
            }
        }
        return true;
    }

    /* Scientific notation: d[.ddd]e[+-]exp */
    if (!ob_buf_push(out, (uint8_t)digits[0])) {
        return false;
    }
    if (k > 1u) {
        if (!ob_buf_push(out, '.') || !ob_buf_append(out, digits + 1u, k - 1u)) {
            return false;
        }
    }
    char expbuf[16];
    int en = snprintf(expbuf, sizeof(expbuf), "e%+d", exp10);
    if (en < 0) {
        return false;
    }
    return ob_buf_append(out, expbuf, (size_t)en);
}

static ob_status_t append_f32_json(ob_buf_t *out, float f) {
    if (!isfinite(f)) {
        return OB_ERR_NON_FINITE_FLOAT;
    }
    if (f == 0.0f) {
        bool ok = signbit(f) ? ob_buf_append(out, "-0", 2u) : ob_buf_push(out, '0');
        return ok ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    }
    char sci[64];
    for (int p = 1; p <= 9; p++) {
        (void)snprintf(sci, sizeof(sci), "%.*e", p - 1, (double)f);
        if (strtof(sci, NULL) == f) {
            break;
        }
    }
    return format_shortest_decimal(out, sci, f < 0.0f) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
}

static ob_status_t append_f64_json(ob_buf_t *out, double d) {
    if (!isfinite(d)) {
        return OB_ERR_NON_FINITE_FLOAT;
    }
    if (d == 0.0) {
        bool ok = signbit(d) ? ob_buf_append(out, "-0", 2u) : ob_buf_push(out, '0');
        return ok ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    }
    char sci[64];
    for (int p = 1; p <= 17; p++) {
        (void)snprintf(sci, sizeof(sci), "%.*e", p - 1, d);
        if (strtod(sci, NULL) == d) {
            break;
        }
    }
    return format_shortest_decimal(out, sci, d < 0.0) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
}

static int bentry_cmp(const void *a, const void *b) {
    const ob_bentry_t *ea = (const ob_bentry_t *)a;
    const ob_bentry_t *eb = (const ob_bentry_t *)b;
    return ob_bytes_cmp((const uint8_t *)ea->key, ea->key_len, (const uint8_t *)eb->key,
                        eb->key_len);
}

static ob_status_t append_bval_json(ob_buf_t *out, ob_bval_t *val, uint32_t depth);

static ob_status_t append_bobj_json(ob_buf_t *out, ob_bobj_t *obj, uint32_t depth) {
    if (depth > OB_MAX_NESTING_DEPTH) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    if (obj->len > 1u) {
        qsort(obj->entries, obj->len, sizeof(ob_bentry_t), bentry_cmp);
    }
    if (!ob_buf_push(out, '{')) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    for (size_t i = 0; i < obj->len; i++) {
        if (i > 0 && !ob_buf_push(out, ',')) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        if (!append_json_escaped(out, obj->entries[i].key, obj->entries[i].key_len) ||
            !ob_buf_push(out, ':')) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        ob_status_t err = append_bval_json(out, &obj->entries[i].val, depth + 1u);
        if (err != OB_OK) {
            return err;
        }
    }
    return ob_buf_push(out, '}') ? OB_OK : OB_ERR_OUT_OF_MEMORY;
}

static ob_status_t append_bval_json(ob_buf_t *out, ob_bval_t *val, uint32_t depth) {
    char numbuf[48];
    switch (val->kind) {
    case OB_BK_NULL:
        return ob_buf_append(out, "null", 4u) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    case OB_BK_BOOL:
        return ob_buf_append_str(out, val->v.b ? "true" : "false") ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    case OB_BK_UINT: {
        int n = snprintf(numbuf, sizeof(numbuf), "%" PRIu64, val->v.u);
        return (n > 0 && ob_buf_append(out, numbuf, (size_t)n)) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    }
    case OB_BK_INT: {
        int n = snprintf(numbuf, sizeof(numbuf), "%" PRId64, val->v.i);
        return (n > 0 && ob_buf_append(out, numbuf, (size_t)n)) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    }
    case OB_BK_FLOAT32:
        return append_f32_json(out, val->v.f32);
    case OB_BK_FLOAT64:
        return append_f64_json(out, val->v.f64);
    case OB_BK_STRING:
        return append_json_escaped(out, val->v.str.ptr, val->v.str.len) ? OB_OK
                                                                        : OB_ERR_OUT_OF_MEMORY;
    case OB_BK_BYTES:
        return append_base64_json(out, val->v.bytes.ptr, val->v.bytes.len) ? OB_OK
                                                                           : OB_ERR_OUT_OF_MEMORY;
    case OB_BK_ARRAY: {
        if (depth > OB_MAX_NESTING_DEPTH) {
            return OB_ERR_DEPTH_EXCEEDED;
        }
        if (!ob_buf_push(out, '[')) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < val->v.arr.len; i++) {
            if (i > 0 && !ob_buf_push(out, ',')) {
                return OB_ERR_OUT_OF_MEMORY;
            }
            ob_status_t err = append_bval_json(out, &val->v.arr.items[i], depth + 1u);
            if (err != OB_OK) {
                return err;
            }
        }
        return ob_buf_push(out, ']') ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    }
    case OB_BK_OBJECT:
        return append_bobj_json(out, &val->v.obj, depth);
    default:
        return OB_ERR_INVALID_ARG;
    }
}

ob_status_t ob_blind_decode_json(const uint8_t *packet, size_t packet_len, ob_buf_t *json_out) {
    if (json_out == NULL || (packet == NULL && packet_len > 0)) {
        return OB_ERR_INVALID_ARG;
    }
    ob_decode_state_t st;
    ob_decode_state_init(&st);
    ob_bobj_t root;
    memset(&root, 0, sizeof(root));
    ob_status_t err = decode_blind_msg(packet, packet_len, NULL, 0, &st, &root);
    if (err != OB_OK) {
        bobj_free(&root);
        return err;
    }
    err = append_bobj_json(json_out, &root, 0);
    bobj_free(&root);
    return err;
}

/* =========================================================================
 * JSON -> OmniBuf Blind Encoder (for GameMaker JSON bridge)
 * ========================================================================= */

typedef struct json_parser {
    const char *s;
    size_t len;
    size_t pos;
} json_parser_t;

static void jp_skip_ws(json_parser_t *jp) {
    while (jp->pos < jp->len) {
        unsigned char c = (unsigned char)jp->s[jp->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            jp->pos++;
        } else {
            break;
        }
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

static bool append_utf8_cp(ob_buf_t *out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        return ob_buf_push(out, (uint8_t)cp);
    }
    if (cp <= 0x7FFu) {
        uint8_t b[2] = {(uint8_t)(0xC0u | (cp >> 6)), (uint8_t)(0x80u | (cp & 0x3Fu))};
        return ob_buf_append(out, b, 2u);
    }
    if (cp <= 0xFFFFu) {
        uint8_t b[3] = {(uint8_t)(0xE0u | (cp >> 12)), (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu)),
                        (uint8_t)(0x80u | (cp & 0x3Fu))};
        return ob_buf_append(out, b, 3u);
    }
    uint8_t b[4] = {(uint8_t)(0xF0u | (cp >> 18)), (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu)),
                    (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu)), (uint8_t)(0x80u | (cp & 0x3Fu))};
    return ob_buf_append(out, b, 4u);
}

static ob_status_t jp_parse_string(json_parser_t *jp, char **out_str, size_t *out_len) {
    jp_skip_ws(jp);
    if (jp->pos >= jp->len || jp->s[jp->pos] != '"') {
        return OB_ERR_JSON_SYNTAX;
    }
    jp->pos++;
    ob_buf_t buf;
    ob_buf_init(&buf);
    while (jp->pos < jp->len) {
        unsigned char c = (unsigned char)jp->s[jp->pos++];
        if (c == '"') {
            if (!ob_valid_utf8(buf.data, buf.len)) {
                ob_buf_free(&buf);
                return OB_ERR_INVALID_UTF8;
            }
            char *res = ob_strndup_mem((const char *)buf.data, buf.len);
            size_t rlen = buf.len;
            ob_buf_free(&buf);
            if (res == NULL) {
                return OB_ERR_OUT_OF_MEMORY;
            }
            *out_str = res;
            *out_len = rlen;
            return OB_OK;
        }
        if (c < 0x20u) {
            ob_buf_free(&buf);
            return OB_ERR_JSON_SYNTAX;
        }
        if (c == '\\') {
            if (jp->pos >= jp->len) {
                ob_buf_free(&buf);
                return OB_ERR_JSON_SYNTAX;
            }
            char e = jp->s[jp->pos++];
            switch (e) {
            case '"':
            case '\\':
            case '/':
                if (!ob_buf_push(&buf, (uint8_t)e)) {
                    ob_buf_free(&buf);
                    return OB_ERR_OUT_OF_MEMORY;
                }
                break;
            case 'b':
                if (!ob_buf_push(&buf, '\b')) {
                    ob_buf_free(&buf);
                    return OB_ERR_OUT_OF_MEMORY;
                }
                break;
            case 'f':
                if (!ob_buf_push(&buf, '\f')) {
                    ob_buf_free(&buf);
                    return OB_ERR_OUT_OF_MEMORY;
                }
                break;
            case 'n':
                if (!ob_buf_push(&buf, '\n')) {
                    ob_buf_free(&buf);
                    return OB_ERR_OUT_OF_MEMORY;
                }
                break;
            case 'r':
                if (!ob_buf_push(&buf, '\r')) {
                    ob_buf_free(&buf);
                    return OB_ERR_OUT_OF_MEMORY;
                }
                break;
            case 't':
                if (!ob_buf_push(&buf, '\t')) {
                    ob_buf_free(&buf);
                    return OB_ERR_OUT_OF_MEMORY;
                }
                break;
            case 'u': {
                if (jp->pos + 4u > jp->len) {
                    ob_buf_free(&buf);
                    return OB_ERR_JSON_SYNTAX;
                }
                int h0 = hex_val(jp->s[jp->pos]);
                int h1 = hex_val(jp->s[jp->pos + 1u]);
                int h2 = hex_val(jp->s[jp->pos + 2u]);
                int h3 = hex_val(jp->s[jp->pos + 3u]);
                if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) {
                    ob_buf_free(&buf);
                    return OB_ERR_JSON_SYNTAX;
                }
                jp->pos += 4u;
                uint32_t cp =
                    ((uint32_t)h0 << 12) | ((uint32_t)h1 << 8) | ((uint32_t)h2 << 4) | (uint32_t)h3;
                if (cp >= 0xD800u && cp <= 0xDBFFu) {
                    if (jp->pos + 6u > jp->len || jp->s[jp->pos] != '\\' ||
                        jp->s[jp->pos + 1u] != 'u') {
                        ob_buf_free(&buf);
                        return OB_ERR_JSON_SYNTAX;
                    }
                    int l0 = hex_val(jp->s[jp->pos + 2u]);
                    int l1 = hex_val(jp->s[jp->pos + 3u]);
                    int l2 = hex_val(jp->s[jp->pos + 4u]);
                    int l3 = hex_val(jp->s[jp->pos + 5u]);
                    if (l0 < 0 || l1 < 0 || l2 < 0 || l3 < 0) {
                        ob_buf_free(&buf);
                        return OB_ERR_JSON_SYNTAX;
                    }
                    uint32_t low = ((uint32_t)l0 << 12) | ((uint32_t)l1 << 8) |
                                   ((uint32_t)l2 << 4) | (uint32_t)l3;
                    if (low < 0xDC00u || low > 0xDFFFu) {
                        ob_buf_free(&buf);
                        return OB_ERR_JSON_SYNTAX;
                    }
                    jp->pos += 6u;
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                    ob_buf_free(&buf);
                    return OB_ERR_JSON_SYNTAX;
                }
                if (!append_utf8_cp(&buf, cp)) {
                    ob_buf_free(&buf);
                    return OB_ERR_OUT_OF_MEMORY;
                }
                break;
            }
            default:
                ob_buf_free(&buf);
                return OB_ERR_JSON_SYNTAX;
            }
        } else {
            if (!ob_buf_push(&buf, c)) {
                ob_buf_free(&buf);
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
    }
    ob_buf_free(&buf);
    return OB_ERR_JSON_SYNTAX;
}

static ob_status_t jp_parse_value(json_parser_t *jp, ob_bval_t *out, uint32_t depth);

static ob_status_t jp_parse_object(json_parser_t *jp, ob_bobj_t *out, uint32_t depth) {
    if (depth > OB_MAX_NESTING_DEPTH) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    jp_skip_ws(jp);
    if (jp->pos >= jp->len || jp->s[jp->pos] != '{') {
        return OB_ERR_JSON_SYNTAX;
    }
    jp->pos++;
    jp_skip_ws(jp);
    if (jp->pos < jp->len && jp->s[jp->pos] == '}') {
        jp->pos++;
        return OB_OK;
    }
    for (;;) {
        char *key = NULL;
        size_t klen = 0;
        ob_status_t err = jp_parse_string(jp, &key, &klen);
        if (err != OB_OK) {
            return err;
        }
        jp_skip_ws(jp);
        if (jp->pos >= jp->len || jp->s[jp->pos] != ':') {
            free(key);
            return OB_ERR_JSON_SYNTAX;
        }
        jp->pos++;
        ob_bval_t val;
        memset(&val, 0, sizeof(val));
        err = jp_parse_value(jp, &val, depth + 1u);
        if (err != OB_OK) {
            free(key);
            return err;
        }
        bool ok = bobj_set(out, key, klen, val);
        free(key);
        if (!ok) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        jp_skip_ws(jp);
        if (jp->pos >= jp->len) {
            return OB_ERR_JSON_SYNTAX;
        }
        if (jp->s[jp->pos] == '}') {
            jp->pos++;
            return OB_OK;
        }
        if (jp->s[jp->pos] != ',') {
            return OB_ERR_JSON_SYNTAX;
        }
        jp->pos++;
    }
}

static ob_status_t jp_parse_value(json_parser_t *jp, ob_bval_t *out, uint32_t depth) {
    if (depth > OB_MAX_NESTING_DEPTH) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    jp_skip_ws(jp);
    if (jp->pos >= jp->len) {
        return OB_ERR_JSON_SYNTAX;
    }
    char c = jp->s[jp->pos];
    if (c == '{') {
        out->kind = OB_BK_OBJECT;
        return jp_parse_object(jp, &out->v.obj, depth);
    }
    if (c == '[') {
        out->kind = OB_BK_ARRAY;
        jp->pos++;
        jp_skip_ws(jp);
        if (jp->pos < jp->len && jp->s[jp->pos] == ']') {
            jp->pos++;
            return OB_OK;
        }
        for (;;) {
            ob_bval_t elem;
            memset(&elem, 0, sizeof(elem));
            ob_status_t err = jp_parse_value(jp, &elem, depth + 1u);
            if (err != OB_OK) {
                bval_free(out);
                return err;
            }
            if (!barr_push(&out->v.arr, elem)) {
                bval_free(out);
                return OB_ERR_OUT_OF_MEMORY;
            }
            jp_skip_ws(jp);
            if (jp->pos >= jp->len) {
                bval_free(out);
                return OB_ERR_JSON_SYNTAX;
            }
            if (jp->s[jp->pos] == ']') {
                jp->pos++;
                return OB_OK;
            }
            if (jp->s[jp->pos] != ',') {
                bval_free(out);
                return OB_ERR_JSON_SYNTAX;
            }
            jp->pos++;
        }
    }
    if (c == '"') {
        char *str = NULL;
        size_t slen = 0;
        ob_status_t err = jp_parse_string(jp, &str, &slen);
        if (err != OB_OK) {
            return err;
        }
        out->kind = OB_BK_STRING;
        out->v.str.ptr = str;
        out->v.str.len = slen;
        return OB_OK;
    }
    if (c == 't' && jp->pos + 4u <= jp->len && memcmp(jp->s + jp->pos, "true", 4u) == 0) {
        jp->pos += 4u;
        out->kind = OB_BK_BOOL;
        out->v.b = true;
        return OB_OK;
    }
    if (c == 'f' && jp->pos + 5u <= jp->len && memcmp(jp->s + jp->pos, "false", 5u) == 0) {
        jp->pos += 5u;
        out->kind = OB_BK_BOOL;
        out->v.b = false;
        return OB_OK;
    }
    if (c == 'n' && jp->pos + 4u <= jp->len && memcmp(jp->s + jp->pos, "null", 4u) == 0) {
        jp->pos += 4u;
        out->kind = OB_BK_NULL;
        return OB_OK;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        size_t start = jp->pos;
        bool is_neg = false;
        bool is_float = false;
        if (jp->s[jp->pos] == '-') {
            is_neg = true;
            jp->pos++;
        }
        if (jp->pos >= jp->len || !(jp->s[jp->pos] >= '0' && jp->s[jp->pos] <= '9')) {
            return OB_ERR_JSON_SYNTAX;
        }
        while (jp->pos < jp->len && jp->s[jp->pos] >= '0' && jp->s[jp->pos] <= '9') {
            jp->pos++;
        }
        if (jp->pos < jp->len && jp->s[jp->pos] == '.') {
            is_float = true;
            jp->pos++;
            if (jp->pos >= jp->len || !(jp->s[jp->pos] >= '0' && jp->s[jp->pos] <= '9')) {
                return OB_ERR_JSON_SYNTAX;
            }
            while (jp->pos < jp->len && jp->s[jp->pos] >= '0' && jp->s[jp->pos] <= '9') {
                jp->pos++;
            }
        }
        if (jp->pos < jp->len && (jp->s[jp->pos] == 'e' || jp->s[jp->pos] == 'E')) {
            is_float = true;
            jp->pos++;
            if (jp->pos < jp->len && (jp->s[jp->pos] == '+' || jp->s[jp->pos] == '-')) {
                jp->pos++;
            }
            if (jp->pos >= jp->len || !(jp->s[jp->pos] >= '0' && jp->s[jp->pos] <= '9')) {
                return OB_ERR_JSON_SYNTAX;
            }
            while (jp->pos < jp->len && jp->s[jp->pos] >= '0' && jp->s[jp->pos] <= '9') {
                jp->pos++;
            }
        }
        size_t nlen = jp->pos - start;
        char *tmp = ob_strndup_mem(jp->s + start, nlen);
        if (tmp == NULL) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        if (!is_float) {
            if (is_neg) {
                if (nlen == 2u && tmp[0] == '-' && tmp[1] == '0') {
                    out->kind = OB_BK_FLOAT64;
                    out->v.f64 = -0.0;
                } else {
                    char *endp = NULL;
                    long long iv = strtoll(tmp, &endp, 10);
                    out->kind = OB_BK_INT;
                    out->v.i = (int64_t)iv;
                }
            } else {
                char *endp = NULL;
                unsigned long long uv = strtoull(tmp, &endp, 10);
                out->kind = OB_BK_UINT;
                out->v.u = (uint64_t)uv;
            }
        } else {
            out->kind = OB_BK_FLOAT64;
            out->v.f64 = strtod(tmp, NULL);
        }
        free(tmp);
        return OB_OK;
    }
    return OB_ERR_JSON_SYNTAX;
}

static bool parse_field_num_key(const char *key, size_t len, uint32_t *out) {
    if (len < 7u || memcmp(key, "field_", 6u) != 0) {
        return false;
    }
    uint64_t v = 0;
    for (size_t i = 6u; i < len; i++) {
        if (key[i] < '0' || key[i] > '9') {
            return false;
        }
        v = v * 10u + (uint64_t)(key[i] - '0');
        if (v > OB_MAX_FIELD_NUM) {
            return false;
        }
    }
    if (v == 0) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

static ob_status_t encode_bobj_wire(const ob_bobj_t *obj, bool self_describing, ob_buf_t *out,
                                    uint32_t depth);

static bool bval_elem_wt_checked(const ob_bval_t *v, uint8_t *out_wt) {
    switch (v->kind) {
    case OB_BK_BOOL:
        *out_wt = OB_WIRE_BOOL_FALSE;
        return true;
    case OB_BK_UINT:
        *out_wt = OB_WIRE_UINT;
        return true;
    case OB_BK_INT:
        *out_wt = OB_WIRE_SINT;
        return true;
    case OB_BK_FLOAT32:
        *out_wt = OB_WIRE_FLOAT32;
        return true;
    case OB_BK_FLOAT64:
        *out_wt = OB_WIRE_FLOAT64;
        return true;
    case OB_BK_STRING:
        *out_wt = OB_WIRE_STRING;
        return true;
    case OB_BK_BYTES:
        *out_wt = OB_WIRE_BYTES;
        return true;
    case OB_BK_ARRAY:
        *out_wt = OB_WIRE_ARRAY;
        return true;
    case OB_BK_OBJECT:
        *out_wt = OB_WIRE_SUBMSG;
        return true;
    case OB_BK_NULL:
    default:
        return false;
    }
}

static bool is_promotable_num_wt(uint8_t wt) {
    return wt == OB_WIRE_UINT || wt == OB_WIRE_SINT || wt == OB_WIRE_FLOAT64;
}

static ob_status_t encode_bval_container_elem(const ob_bval_t *v, uint8_t elem_wt,
                                              bool self_describing, ob_buf_t *out, uint32_t depth) {
    switch (elem_wt) {
    case OB_WIRE_BOOL_FALSE:
        if (v->kind != OB_BK_BOOL) {
            return OB_ERR_INVALID_ARG;
        }
        return ob_buf_push(out, v->v.b ? 1u : 0u) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    case OB_WIRE_UINT:
        if (v->kind != OB_BK_UINT) {
            return OB_ERR_INVALID_ARG;
        }
        return ob_buf_append_varint(out, v->v.u) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    case OB_WIRE_SINT:
        if (v->kind == OB_BK_INT) {
            return ob_buf_append_varint(out, ob_zigzag_encode(v->v.i)) ? OB_OK
                                                                       : OB_ERR_OUT_OF_MEMORY;
        }
        if (v->kind == OB_BK_UINT && v->v.u <= (uint64_t)INT64_MAX) {
            return ob_buf_append_varint(out, ob_zigzag_encode((int64_t)v->v.u))
                       ? OB_OK
                       : OB_ERR_OUT_OF_MEMORY;
        }
        return OB_ERR_INVALID_ARG;
    case OB_WIRE_FLOAT32:
        if (v->kind != OB_BK_FLOAT32) {
            return OB_ERR_INVALID_ARG;
        }
        return ob_buf_append_f32_le(out, v->v.f32) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    case OB_WIRE_FLOAT64: {
        double d = 0.0;
        if (v->kind == OB_BK_FLOAT64) {
            d = v->v.f64;
        } else if (v->kind == OB_BK_INT) {
            d = (double)v->v.i;
        } else if (v->kind == OB_BK_UINT) {
            d = (double)v->v.u;
        } else {
            return OB_ERR_INVALID_ARG;
        }
        return ob_buf_append_f64_le(out, d) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    }
    case OB_WIRE_STRING:
        if (v->kind != OB_BK_STRING) {
            return OB_ERR_INVALID_ARG;
        }
        return ob_buf_append_string_payload(out, v->v.str.ptr, v->v.str.len) ? OB_OK
                                                                             : OB_ERR_OUT_OF_MEMORY;
    case OB_WIRE_BYTES:
        if (v->kind != OB_BK_BYTES) {
            return OB_ERR_INVALID_ARG;
        }
        return ob_buf_append_bytes_payload(out, v->v.bytes.ptr, v->v.bytes.len)
                   ? OB_OK
                   : OB_ERR_OUT_OF_MEMORY;
    case OB_WIRE_SUBMSG: {
        if (v->kind != OB_BK_OBJECT) {
            return OB_ERR_INVALID_ARG;
        }
        size_t lp = ob_buf_begin_container(out);
        ob_status_t err = encode_bobj_wire(&v->v.obj, self_describing, out, depth + 1u);
        if (err != OB_OK) {
            return err;
        }
        return ob_buf_end_container(out, lp) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    }
    case OB_WIRE_ARRAY: {
        if (v->kind != OB_BK_ARRAY) {
            return OB_ERR_INVALID_ARG;
        }
        if (depth + 1u > OB_MAX_NESTING_DEPTH) {
            return OB_ERR_DEPTH_EXCEEDED;
        }
        uint8_t inner_wt = OB_WIRE_UINT;
        bool has_large_u64 = false;
        if (v->v.arr.len > 0) {
            if (!bval_elem_wt_checked(&v->v.arr.items[0], &inner_wt)) {
                return OB_ERR_INVALID_ARG;
            }
            if (v->v.arr.items[0].kind == OB_BK_UINT &&
                v->v.arr.items[0].v.u > (uint64_t)INT64_MAX) {
                has_large_u64 = true;
            }
            for (size_t i = 1; i < v->v.arr.len; i++) {
                const ob_bval_t *elem = &v->v.arr.items[i];
                uint8_t kwt = 0;
                if (!bval_elem_wt_checked(elem, &kwt)) {
                    return OB_ERR_INVALID_ARG;
                }
                if (elem->kind == OB_BK_UINT && elem->v.u > (uint64_t)INT64_MAX) {
                    has_large_u64 = true;
                }
                if (kwt != inner_wt) {
                    if (is_promotable_num_wt(inner_wt) && is_promotable_num_wt(kwt)) {
                        inner_wt = (inner_wt == OB_WIRE_FLOAT64 || kwt == OB_WIRE_FLOAT64)
                                       ? OB_WIRE_FLOAT64
                                       : OB_WIRE_SINT;
                    } else {
                        return OB_ERR_INVALID_ARG;
                    }
                }
            }
            if (inner_wt == OB_WIRE_SINT && has_large_u64) {
                inner_wt = OB_WIRE_FLOAT64;
            }
        }
        size_t lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, inner_wt) || !ob_buf_append_varint(out, (uint64_t)v->v.arr.len)) {
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < v->v.arr.len; i++) {
            ob_status_t err = encode_bval_container_elem(&v->v.arr.items[i], inner_wt,
                                                         self_describing, out, depth + 1u);
            if (err != OB_OK) {
                return err;
            }
        }
        return ob_buf_end_container(out, lp) ? OB_OK : OB_ERR_OUT_OF_MEMORY;
    }
    default:
        return OB_ERR_INVALID_ARG;
    }
}

static ob_status_t encode_bobj_wire(const ob_bobj_t *obj, bool self_describing, ob_buf_t *out,
                                    uint32_t depth) {
    if (depth > OB_MAX_NESTING_DEPTH) {
        return OB_ERR_DEPTH_EXCEEDED;
    }
    if (obj->len == 0) {
        return OB_OK;
    }

    uint32_t *fnums = (uint32_t *)calloc(obj->len, sizeof(uint32_t));
    if (fnums == NULL) {
        return OB_ERR_OUT_OF_MEMORY;
    }
    uint32_t next_auto = 1u;
    for (size_t i = 0; i < obj->len; i++) {
        uint32_t fn = 0;
        if (parse_field_num_key(obj->entries[i].key, obj->entries[i].key_len, &fn)) {
            fnums[i] = fn;
            if (fn >= next_auto) {
                next_auto = fn + 1u;
            }
        }
    }
    for (size_t i = 0; i < obj->len; i++) {
        if (fnums[i] == 0) {
            fnums[i] = next_auto++;
        }
    }

    if (self_describing) {
        if (!ob_buf_push(out, OB_FIELD0_TAG_BYTE)) {
            free(fnums);
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t f0_lp = ob_buf_begin_container(out);
        /* Field #2: fields map<uint32, string> tag = (2 << 4) | 14 = 46 -> 0x5D */
        if (!ob_buf_push(out, 0x5Du)) {
            free(fnums);
            return OB_ERR_OUT_OF_MEMORY;
        }
        size_t map_lp = ob_buf_begin_container(out);
        if (!ob_buf_push(out, OB_WIRE_UINT) || !ob_buf_push(out, OB_WIRE_STRING) ||
            !ob_buf_append_varint(out, (uint64_t)obj->len)) {
            free(fnums);
            return OB_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < obj->len; i++) {
            if (!ob_buf_append_varint(out, fnums[i]) ||
                !ob_buf_append_string_payload(out, obj->entries[i].key, obj->entries[i].key_len)) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
        }
        if (!ob_buf_end_container(out, map_lp) || !ob_buf_end_container(out, f0_lp)) {
            free(fnums);
            return OB_ERR_OUT_OF_MEMORY;
        }
    }

    for (size_t i = 0; i < obj->len; i++) {
        const ob_bval_t *v = &obj->entries[i].val;
        uint32_t fn = fnums[i];
        switch (v->kind) {
        case OB_BK_NULL:
            break;
        case OB_BK_BOOL:
            if (!ob_buf_append_tag(out, fn, v->v.b ? OB_WIRE_BOOL_TRUE : OB_WIRE_BOOL_FALSE)) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
            break;
        case OB_BK_UINT:
            if (!ob_buf_append_tag(out, fn, OB_WIRE_UINT) || !ob_buf_append_varint(out, v->v.u)) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
            break;
        case OB_BK_INT:
            if (!ob_buf_append_tag(out, fn, OB_WIRE_SINT) ||
                !ob_buf_append_varint(out, ob_zigzag_encode(v->v.i))) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
            break;
        case OB_BK_FLOAT64:
            if (!ob_buf_append_tag(out, fn, OB_WIRE_FLOAT64) ||
                !ob_buf_append_f64_le(out, v->v.f64)) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
            break;
        case OB_BK_STRING:
            if (!ob_buf_append_tag(out, fn, OB_WIRE_STRING) ||
                !ob_buf_append_string_payload(out, v->v.str.ptr, v->v.str.len)) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
            break;
        case OB_BK_FLOAT32:
            if (!ob_buf_append_tag(out, fn, OB_WIRE_FLOAT32) ||
                !ob_buf_append_f32_le(out, v->v.f32)) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
            break;
        case OB_BK_BYTES:
            if (!ob_buf_append_tag(out, fn, OB_WIRE_BYTES) ||
                !ob_buf_append_bytes_payload(out, v->v.bytes.ptr, v->v.bytes.len)) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
            break;
        case OB_BK_OBJECT: {
            if (!ob_buf_append_tag(out, fn, OB_WIRE_SUBMSG)) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
            size_t lp = ob_buf_begin_container(out);
            ob_status_t err = encode_bobj_wire(&v->v.obj, self_describing, out, depth + 1u);
            if (err != OB_OK) {
                free(fnums);
                return err;
            }
            if (!ob_buf_end_container(out, lp)) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
            break;
        }
        case OB_BK_ARRAY: {
            if (!ob_buf_append_tag(out, fn, OB_WIRE_ARRAY)) {
                free(fnums);
                return OB_ERR_OUT_OF_MEMORY;
            }
            ob_status_t err =
                encode_bval_container_elem(v, OB_WIRE_ARRAY, self_describing, out, depth);
            if (err != OB_OK) {
                free(fnums);
                return err;
            }
            break;
        }
        }
    }
    free(fnums);
    return OB_OK;
}

ob_status_t ob_blind_encode_json(const char *json_str, size_t json_len, bool self_describing,
                                 ob_buf_t *wire_out) {
    if (json_str == NULL || wire_out == NULL) {
        return OB_ERR_INVALID_ARG;
    }
    json_parser_t jp;
    jp.s = json_str;
    jp.len = json_len;
    jp.pos = 0;

    ob_bobj_t root;
    memset(&root, 0, sizeof(root));
    ob_status_t err = jp_parse_object(&jp, &root, 0);
    if (err != OB_OK) {
        bobj_free(&root);
        return err;
    }
    jp_skip_ws(&jp);
    if (jp.pos != jp.len) {
        bobj_free(&root);
        return OB_ERR_JSON_SYNTAX;
    }
    err = encode_bobj_wire(&root, self_describing, wire_out, 0);
    bobj_free(&root);
    return err;
}
