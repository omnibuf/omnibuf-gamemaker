#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "omnibuf_gm.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __APPLE__
#include <mach/mach_time.h>
#include <sys/sysctl.h>
#endif

/* =========================================================================
 * Timing & Compiler Barrier Helpers
 * ========================================================================= */

static uint64_t now_ns(void) {
#ifdef __APPLE__
    static mach_timebase_info_data_t tb = {0, 0};
    if (tb.denom == 0) {
        mach_timebase_info(&tb);
    }
    uint64_t t = mach_absolute_time();
    uint64_t num = (uint64_t)tb.numer;
    uint64_t den = (uint64_t)tb.denom;
    return (t / den) * num + ((t % den) * num) / den;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

static volatile uint64_t g_sink = 0;

static void sink_u64(uint64_t v) {
    g_sink ^= v;
}

static void sink_buf(const ob_buf_t *b) {
    uint64_t h = (uint64_t)b->len;
    if (b->len > 0) {
        h ^= ((uint64_t)b->data[0] << 8) | (uint64_t)b->data[b->len - 1u];
    }
    g_sink ^= h;
}

/* =========================================================================
 * PeerUpdate Fixtures & Full-Message FNV-1a Checksum
 * ========================================================================= */

static ob_str_t make_str(const char *s) {
    ob_str_t r;
    r.len = strlen(s);
    r.data = (char *)malloc(r.len + 1u);
    memcpy(r.data, s, r.len + 1u);
    return r;
}

static ob_peer_update_t create_sample_peer_update(void) {
    ob_peer_update_t p;
    memset(&p, 0, sizeof(p));
    p.asn = 64512u;
    p.router_id = make_str("edge-rtr-fra01.core.backbone.net");
    p.active = true;
    p.uptime_sec = 1849203ULL;
    p.rssi_dbm = -62;
    p.cpu_load = 0.42875;

    static const char *kTags[4] = {"tier1", "ebgp", "eu-central", "ixp-de-cix"};
    p.tags_len = 4u;
    p.tags = (ob_str_t *)calloc(4u, sizeof(ob_str_t));
    for (size_t i = 0; i < 4u; i++) {
        p.tags[i] = make_str(kTags[i]);
    }

    static const uint32_t kPrefixes[6] = {167772160u,  172032000u, 3232235520u,
                                          2886729728u, 134744072u, 134743040u};
    p.prefixes_len = 6u;
    p.prefixes = (uint32_t *)malloc(6u * sizeof(uint32_t));
    memcpy(p.prefixes, kPrefixes, sizeof(kPrefixes));

    p.has_location = true;
    p.location.region = make_str("eu-central-1");
    p.location.datacenter = make_str("FRA-Equinix-FR5");
    p.location.city = make_str("Frankfurt");
    p.location.rack = 42u;
    p.location.latitude = 50.1109f;
    p.location.longitude = 8.6821f;

    p.neighbors_len = 4u;
    p.neighbors = (ob_neighbor_t *)calloc(4u, sizeof(ob_neighbor_t));
    p.neighbors[0].peer_asn = 3356u;
    p.neighbors[0].router = make_str("ae0.fra1.level3.net");
    p.neighbors[0].latency_us = 850u;
    p.neighbors[0].established = true;

    p.neighbors[1].peer_asn = 1299u;
    p.neighbors[1].router = make_str("ffm-b5-link.telia.net");
    p.neighbors[1].latency_us = 920u;
    p.neighbors[1].established = true;

    p.neighbors[2].peer_asn = 174u;
    p.neighbors[2].router = make_str("be2040.ccr41.fra03.atlas.cogentco.com");
    p.neighbors[2].latency_us = 1120u;
    p.neighbors[2].established = true;

    p.neighbors[3].peer_asn = 2914u;
    p.neighbors[3].router = make_str("ae-12.r24.frnkge08.de.bb.gin.ntt.net");
    p.neighbors[3].latency_us = 980u;
    p.neighbors[3].established = false;

    p.sequence = 9876543210ULL;
    return p;
}

static ob_peer_update_t create_peer_update_32_neighbors(void) {
    ob_peer_update_t base = create_sample_peer_update();
    ob_neighbor_t *expanded = (ob_neighbor_t *)calloc(32u, sizeof(ob_neighbor_t));
    for (size_t rep = 0; rep < 8u; rep++) {
        for (size_t i = 0; i < 4u; i++) {
            ob_neighbor_t *dst = &expanded[rep * 4u + i];
            dst->peer_asn = base.neighbors[i].peer_asn;
            dst->router = make_str(base.neighbors[i].router.data);
            dst->latency_us = base.neighbors[i].latency_us;
            dst->established = base.neighbors[i].established;
        }
    }
    for (size_t i = 0; i < base.neighbors_len; i++) {
        free(base.neighbors[i].router.data);
    }
    free(base.neighbors);
    base.neighbors = expanded;
    base.neighbors_len = 32u;
    return base;
}

static uint64_t mix_u64(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
}

static uint64_t mix_str(uint64_t h, const ob_str_t *s) {
    h = mix_u64(h, (uint64_t)s->len);
    uint64_t fnv = 14695981039346656037ULL;
    for (size_t i = 0; i < s->len; i++) {
        fnv ^= (uint64_t)(unsigned char)s->data[i];
        fnv *= 1099511628211ULL;
    }
    return mix_u64(h, fnv);
}

static uint64_t peer_checksum(const ob_peer_update_t *p) {
    uint64_t h = 0xcbf29ce484222325ULL;
    h = mix_u64(h, p->asn);
    h = mix_str(h, &p->router_id);
    h = mix_u64(h, p->active ? 1ULL : 0ULL);
    h = mix_u64(h, p->uptime_sec);
    h = mix_u64(h, (uint64_t)(int64_t)p->rssi_dbm);
    h = mix_u64(h, ob_f64_to_bits(p->cpu_load));
    h = mix_u64(h, (uint64_t)p->tags_len);
    for (size_t i = 0; i < p->tags_len; i++) {
        h = mix_str(h, &p->tags[i]);
    }
    h = mix_u64(h, (uint64_t)p->prefixes_len);
    for (size_t i = 0; i < p->prefixes_len; i++) {
        h = mix_u64(h, p->prefixes[i]);
    }
    h = mix_u64(h, p->has_location ? 1ULL : 0ULL);
    if (p->has_location) {
        h = mix_str(h, &p->location.region);
        h = mix_str(h, &p->location.datacenter);
        h = mix_str(h, &p->location.city);
        h = mix_u64(h, p->location.rack);
        h = mix_u64(h, ob_f32_to_bits(p->location.latitude));
        h = mix_u64(h, ob_f32_to_bits(p->location.longitude));
    }
    h = mix_u64(h, (uint64_t)p->neighbors_len);
    for (size_t i = 0; i < p->neighbors_len; i++) {
        h = mix_u64(h, p->neighbors[i].peer_asn);
        h = mix_str(h, &p->neighbors[i].router);
        h = mix_u64(h, p->neighbors[i].latency_us);
        h = mix_u64(h, p->neighbors[i].established ? 1ULL : 0ULL);
    }
    h = mix_u64(h, p->sequence);
    return h;
}

static uint64_t mix_str_view(uint64_t h, const ob_str_view_t *s) {
    h = mix_u64(h, (uint64_t)s->len);
    uint64_t fnv = 14695981039346656037ULL;
    for (size_t i = 0; i < s->len; i++) {
        fnv ^= (uint64_t)(unsigned char)s->data[i];
        fnv *= 1099511628211ULL;
    }
    return mix_u64(h, fnv);
}

static uint64_t peer_view_checksum(const ob_peer_update_view_t *p) {
    uint64_t h = 0xcbf29ce484222325ULL;
    h = mix_u64(h, p->asn);
    h = mix_str_view(h, &p->router_id);
    h = mix_u64(h, p->active ? 1ULL : 0ULL);
    h = mix_u64(h, p->uptime_sec);
    h = mix_u64(h, (uint64_t)(int64_t)p->rssi_dbm);
    h = mix_u64(h, ob_f64_to_bits(p->cpu_load));
    h = mix_u64(h, (uint64_t)p->tags_len);
    for (size_t i = 0; i < p->tags_len; i++) {
        h = mix_str_view(h, &p->tags[i]);
    }
    h = mix_u64(h, (uint64_t)p->prefixes_len);
    for (size_t i = 0; i < p->prefixes_len; i++) {
        h = mix_u64(h, p->prefixes[i]);
    }
    h = mix_u64(h, p->has_location ? 1ULL : 0ULL);
    if (p->has_location) {
        h = mix_str_view(h, &p->location.region);
        h = mix_str_view(h, &p->location.datacenter);
        h = mix_str_view(h, &p->location.city);
        h = mix_u64(h, p->location.rack);
        h = mix_u64(h, ob_f32_to_bits(p->location.latitude));
        h = mix_u64(h, ob_f32_to_bits(p->location.longitude));
    }
    h = mix_u64(h, (uint64_t)p->neighbors_len);
    for (size_t i = 0; i < p->neighbors_len; i++) {
        h = mix_u64(h, p->neighbors[i].peer_asn);
        h = mix_str_view(h, &p->neighbors[i].router);
        h = mix_u64(h, p->neighbors[i].latency_us);
        h = mix_u64(h, p->neighbors[i].established ? 1ULL : 0ULL);
    }
    h = mix_u64(h, p->sequence);
    return h;
}

static uint64_t peer_view_digest_light(const ob_peer_update_view_t *p) {
    uint64_t d = (uint64_t)p->asn ^ p->router_id.len ^ (p->active ? 1ULL : 0ULL) ^ p->uptime_sec ^
                 (uint64_t)(int64_t)p->rssi_dbm ^ ob_f64_to_bits(p->cpu_load) ^ p->tags_len ^
                 p->prefixes_len ^ p->neighbors_len ^ p->sequence;
    if (p->has_location) {
        d ^= p->location.region.len ^ p->location.datacenter.len ^ p->location.city.len ^
             (uint64_t)p->location.rack;
    }
    return d;
}

/* =========================================================================
 * Protobuf LEB128 Wire Codec for PeerUpdate (341B canonical proto3)
 * ========================================================================= */

static size_t pb_varint_size(uint64_t v) {
    size_t n = 1u;
    while (v >= 0x80u) {
        v >>= 7;
        n++;
    }
    return n;
}

static void pb_write_varint(ob_buf_t *b, uint64_t v) {
    uint8_t tmp[10];
    size_t n = 0;
    while (v >= 0x80u) {
        tmp[n++] = (uint8_t)((v & 0x7Fu) | 0x80u);
        v >>= 7;
    }
    tmp[n++] = (uint8_t)v;
    (void)ob_buf_append(b, tmp, n);
}

static bool pb_read_varint(const uint8_t *buf, size_t len, size_t *pos, uint64_t *out) {
    uint64_t v = 0;
    unsigned shift = 0;
    while (*pos < len && shift < 64u) {
        uint8_t byte = buf[(*pos)++];
        v |= (uint64_t)(byte & 0x7Fu) << shift;
        if ((byte & 0x80u) == 0) {
            *out = v;
            return true;
        }
        shift += 7u;
    }
    return false;
}

static size_t pb_location_size(const ob_location_t *loc) {
    size_t sz = 0;
    if (loc->region.len > 0) {
        sz += 1u + pb_varint_size(loc->region.len) + loc->region.len;
    }
    if (loc->datacenter.len > 0) {
        sz += 1u + pb_varint_size(loc->datacenter.len) + loc->datacenter.len;
    }
    if (loc->city.len > 0) {
        sz += 1u + pb_varint_size(loc->city.len) + loc->city.len;
    }
    if (loc->rack != 0) {
        sz += 1u + pb_varint_size(loc->rack);
    }
    if (ob_f32_to_bits(loc->latitude) != 0) {
        sz += 1u + 4u;
    }
    if (ob_f32_to_bits(loc->longitude) != 0) {
        sz += 1u + 4u;
    }
    return sz;
}

static size_t pb_neighbor_size(const ob_neighbor_t *nb) {
    size_t sz = 0;
    if (nb->peer_asn != 0) {
        sz += 1u + pb_varint_size(nb->peer_asn);
    }
    if (nb->router.len > 0) {
        sz += 1u + pb_varint_size(nb->router.len) + nb->router.len;
    }
    if (nb->latency_us != 0) {
        sz += 1u + pb_varint_size(nb->latency_us);
    }
    if (nb->established) {
        sz += 2u;
    }
    return sz;
}

static void pb_encode_peer_update(const ob_peer_update_t *p, ob_buf_t *out) {
    if (p->asn != 0) {
        pb_write_varint(out, (1u << 3) | 0u);
        pb_write_varint(out, p->asn);
    }
    if (p->router_id.len > 0) {
        pb_write_varint(out, (2u << 3) | 2u);
        pb_write_varint(out, p->router_id.len);
        (void)ob_buf_append(out, p->router_id.data, p->router_id.len);
    }
    if (p->active) {
        pb_write_varint(out, (3u << 3) | 0u);
        (void)ob_buf_push(out, 1u);
    }
    if (p->uptime_sec != 0) {
        pb_write_varint(out, (4u << 3) | 0u);
        pb_write_varint(out, p->uptime_sec);
    }
    if (p->rssi_dbm != 0) {
        pb_write_varint(out, (5u << 3) | 0u);
        pb_write_varint(out, ob_zigzag_encode((int64_t)p->rssi_dbm));
    }
    if (ob_f64_to_bits(p->cpu_load) != 0) {
        pb_write_varint(out, (6u << 3) | 1u);
        (void)ob_buf_append_f64_le(out, p->cpu_load);
    }
    for (size_t i = 0; i < p->tags_len; i++) {
        pb_write_varint(out, (7u << 3) | 2u);
        pb_write_varint(out, p->tags[i].len);
        (void)ob_buf_append(out, p->tags[i].data, p->tags[i].len);
    }
    if (p->prefixes_len > 0) {
        size_t packed_len = 0;
        for (size_t i = 0; i < p->prefixes_len; i++) {
            packed_len += pb_varint_size(p->prefixes[i]);
        }
        pb_write_varint(out, (8u << 3) | 2u);
        pb_write_varint(out, packed_len);
        for (size_t i = 0; i < p->prefixes_len; i++) {
            pb_write_varint(out, p->prefixes[i]);
        }
    }
    if (p->has_location) {
        size_t lsz = pb_location_size(&p->location);
        pb_write_varint(out, (9u << 3) | 2u);
        pb_write_varint(out, lsz);
        if (p->location.region.len > 0) {
            pb_write_varint(out, (1u << 3) | 2u);
            pb_write_varint(out, p->location.region.len);
            (void)ob_buf_append(out, p->location.region.data, p->location.region.len);
        }
        if (p->location.datacenter.len > 0) {
            pb_write_varint(out, (2u << 3) | 2u);
            pb_write_varint(out, p->location.datacenter.len);
            (void)ob_buf_append(out, p->location.datacenter.data, p->location.datacenter.len);
        }
        if (p->location.city.len > 0) {
            pb_write_varint(out, (3u << 3) | 2u);
            pb_write_varint(out, p->location.city.len);
            (void)ob_buf_append(out, p->location.city.data, p->location.city.len);
        }
        if (p->location.rack != 0) {
            pb_write_varint(out, (4u << 3) | 0u);
            pb_write_varint(out, p->location.rack);
        }
        if (ob_f32_to_bits(p->location.latitude) != 0) {
            pb_write_varint(out, (5u << 3) | 5u);
            (void)ob_buf_append_f32_le(out, p->location.latitude);
        }
        if (ob_f32_to_bits(p->location.longitude) != 0) {
            pb_write_varint(out, (6u << 3) | 5u);
            (void)ob_buf_append_f32_le(out, p->location.longitude);
        }
    }
    for (size_t i = 0; i < p->neighbors_len; i++) {
        const ob_neighbor_t *nb = &p->neighbors[i];
        size_t nsz = pb_neighbor_size(nb);
        pb_write_varint(out, (10u << 3) | 2u);
        pb_write_varint(out, nsz);
        if (nb->peer_asn != 0) {
            pb_write_varint(out, (1u << 3) | 0u);
            pb_write_varint(out, nb->peer_asn);
        }
        if (nb->router.len > 0) {
            pb_write_varint(out, (2u << 3) | 2u);
            pb_write_varint(out, nb->router.len);
            (void)ob_buf_append(out, nb->router.data, nb->router.len);
        }
        if (nb->latency_us != 0) {
            pb_write_varint(out, (3u << 3) | 0u);
            pb_write_varint(out, nb->latency_us);
        }
        if (nb->established) {
            pb_write_varint(out, (4u << 3) | 0u);
            (void)ob_buf_push(out, 1u);
        }
    }
    if (p->sequence != 0) {
        pb_write_varint(out, (11u << 3) | 0u);
        pb_write_varint(out, p->sequence);
    }
}

static bool pb_set_str(ob_str_t *dst, const uint8_t *src, size_t len) {
    if (!ob_valid_utf8(src, len)) {
        return false;
    }
    char *copy = (char *)malloc(len + 1u);
    if (copy == NULL) {
        return false;
    }
    memcpy(copy, src, len);
    copy[len] = '\0';
    free(dst->data);
    dst->data = copy;
    dst->len = len;
    return true;
}

static bool pb_decode_location(const uint8_t *buf, size_t len, ob_location_t *loc) {
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!pb_read_varint(buf, len, &pos, &tag)) {
            return false;
        }
        uint32_t fn = (uint32_t)(tag >> 3);
        uint32_t wt = (uint32_t)(tag & 7u);
        if (fn >= 1u && fn <= 3u && wt == 2u) {
            uint64_t slen = 0;
            if (!pb_read_varint(buf, len, &pos, &slen) || slen > len - pos) {
                return false;
            }
            ob_str_t *dst = (fn == 1u) ? &loc->region : (fn == 2u) ? &loc->datacenter : &loc->city;
            if (!pb_set_str(dst, buf + pos, (size_t)slen)) {
                return false;
            }
            pos += (size_t)slen;
        } else if (fn == 4u && wt == 0u) {
            uint64_t v = 0;
            if (!pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            loc->rack = (uint32_t)v;
        } else if ((fn == 5u || fn == 6u) && wt == 5u) {
            if (len - pos < 4u) {
                return false;
            }
            float f = ob_bits_to_f32(ob_read_u32_le(buf + pos));
            pos += 4u;
            if (fn == 5u) {
                loc->latitude = f;
            } else {
                loc->longitude = f;
            }
        } else {
            return false;
        }
    }
    return true;
}

static bool pb_decode_neighbor(const uint8_t *buf, size_t len, ob_neighbor_t *nb) {
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!pb_read_varint(buf, len, &pos, &tag)) {
            return false;
        }
        uint32_t fn = (uint32_t)(tag >> 3);
        uint32_t wt = (uint32_t)(tag & 7u);
        if (fn == 1u && wt == 0u) {
            uint64_t v = 0;
            if (!pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            nb->peer_asn = (uint32_t)v;
        } else if (fn == 2u && wt == 2u) {
            uint64_t slen = 0;
            if (!pb_read_varint(buf, len, &pos, &slen) || slen > len - pos) {
                return false;
            }
            if (!pb_set_str(&nb->router, buf + pos, (size_t)slen)) {
                return false;
            }
            pos += (size_t)slen;
        } else if (fn == 3u && wt == 0u) {
            uint64_t v = 0;
            if (!pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            nb->latency_us = (uint32_t)v;
        } else if (fn == 4u && wt == 0u) {
            uint64_t v = 0;
            if (!pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            nb->established = (v != 0);
        } else {
            return false;
        }
    }
    return true;
}

static bool pb_decode_peer_update(const uint8_t *buf, size_t len, ob_peer_update_t *out) {
    memset(out, 0, sizeof(*out));
    size_t pos = 0;
    size_t tags_cap = 0;
    size_t pref_cap = 0;
    size_t nb_cap = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!pb_read_varint(buf, len, &pos, &tag)) {
            ob_peer_update_free(out);
            return false;
        }
        uint32_t fn = (uint32_t)(tag >> 3);
        uint32_t wt = (uint32_t)(tag & 7u);
        switch (fn) {
        case 1u: {
            uint64_t v = 0;
            if (wt != 0u || !pb_read_varint(buf, len, &pos, &v)) {
                ob_peer_update_free(out);
                return false;
            }
            out->asn = (uint32_t)v;
            break;
        }
        case 2u: {
            uint64_t slen = 0;
            if (wt != 2u || !pb_read_varint(buf, len, &pos, &slen) || slen > len - pos ||
                !pb_set_str(&out->router_id, buf + pos, (size_t)slen)) {
                ob_peer_update_free(out);
                return false;
            }
            pos += (size_t)slen;
            break;
        }
        case 3u: {
            uint64_t v = 0;
            if (wt != 0u || !pb_read_varint(buf, len, &pos, &v)) {
                ob_peer_update_free(out);
                return false;
            }
            out->active = (v != 0);
            break;
        }
        case 4u: {
            uint64_t v = 0;
            if (wt != 0u || !pb_read_varint(buf, len, &pos, &v)) {
                ob_peer_update_free(out);
                return false;
            }
            out->uptime_sec = v;
            break;
        }
        case 5u: {
            uint64_t v = 0;
            if (wt != 0u || !pb_read_varint(buf, len, &pos, &v)) {
                ob_peer_update_free(out);
                return false;
            }
            out->rssi_dbm = (int32_t)ob_zigzag_decode(v);
            break;
        }
        case 6u:
            if (wt != 1u || len - pos < 8u) {
                ob_peer_update_free(out);
                return false;
            }
            out->cpu_load = ob_bits_to_f64(ob_read_u64_le(buf + pos));
            pos += 8u;
            break;
        case 7u: {
            uint64_t slen = 0;
            if (wt != 2u || !pb_read_varint(buf, len, &pos, &slen) || slen > len - pos) {
                ob_peer_update_free(out);
                return false;
            }
            if (out->tags_len == tags_cap) {
                tags_cap = tags_cap == 0 ? 8u : tags_cap * 2u;
                out->tags = (ob_str_t *)realloc(out->tags, tags_cap * sizeof(ob_str_t));
            }
            out->tags[out->tags_len].data = NULL;
            out->tags[out->tags_len].len = 0;
            if (!pb_set_str(&out->tags[out->tags_len], buf + pos, (size_t)slen)) {
                ob_peer_update_free(out);
                return false;
            }
            out->tags_len++;
            pos += (size_t)slen;
            break;
        }
        case 8u: {
            uint64_t blen = 0;
            if (wt != 2u || !pb_read_varint(buf, len, &pos, &blen) || blen > len - pos) {
                ob_peer_update_free(out);
                return false;
            }
            size_t end = pos + (size_t)blen;
            while (pos < end) {
                uint64_t v = 0;
                if (!pb_read_varint(buf, end, &pos, &v)) {
                    ob_peer_update_free(out);
                    return false;
                }
                if (out->prefixes_len == pref_cap) {
                    pref_cap = pref_cap == 0 ? 8u : pref_cap * 2u;
                    out->prefixes = (uint32_t *)realloc(out->prefixes, pref_cap * sizeof(uint32_t));
                }
                out->prefixes[out->prefixes_len++] = (uint32_t)v;
            }
            break;
        }
        case 9u: {
            uint64_t blen = 0;
            if (wt != 2u || !pb_read_varint(buf, len, &pos, &blen) || blen > len - pos) {
                ob_peer_update_free(out);
                return false;
            }
            out->has_location = true;
            if (!pb_decode_location(buf + pos, (size_t)blen, &out->location)) {
                ob_peer_update_free(out);
                return false;
            }
            pos += (size_t)blen;
            break;
        }
        case 10u: {
            uint64_t blen = 0;
            if (wt != 2u || !pb_read_varint(buf, len, &pos, &blen) || blen > len - pos) {
                ob_peer_update_free(out);
                return false;
            }
            if (out->neighbors_len == nb_cap) {
                nb_cap = nb_cap == 0 ? 8u : nb_cap * 2u;
                out->neighbors =
                    (ob_neighbor_t *)realloc(out->neighbors, nb_cap * sizeof(ob_neighbor_t));
            }
            ob_neighbor_t *nb = &out->neighbors[out->neighbors_len++];
            memset(nb, 0, sizeof(*nb));
            if (!pb_decode_neighbor(buf + pos, (size_t)blen, nb)) {
                ob_peer_update_free(out);
                return false;
            }
            pos += (size_t)blen;
            break;
        }
        case 11u: {
            uint64_t v = 0;
            if (wt != 0u || !pb_read_varint(buf, len, &pos, &v)) {
                ob_peer_update_free(out);
                return false;
            }
            out->sequence = v;
            break;
        }
        default:
            ob_peer_update_free(out);
            return false;
        }
    }
    return true;
}

/* Symmetrical zero-copy Protobuf LEB128 view decoder (borrowed strings + stack arena). */
static bool pb_decode_location_view(const uint8_t *buf, size_t len, ob_location_view_t *loc) {
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!pb_read_varint(buf, len, &pos, &tag)) {
            return false;
        }
        uint32_t fn = (uint32_t)(tag >> 3);
        uint32_t wt = (uint32_t)(tag & 7u);
        if (fn >= 1u && fn <= 3u && wt == 2u) {
            uint64_t slen = 0;
            if (!pb_read_varint(buf, len, &pos, &slen) || slen > len - pos ||
                !ob_valid_utf8(buf + pos, (size_t)slen)) {
                return false;
            }
            ob_str_view_t *dst = (fn == 1u)   ? &loc->region
                                 : (fn == 2u) ? &loc->datacenter
                                              : &loc->city;
            dst->data = (const char *)(buf + pos);
            dst->len = (size_t)slen;
            pos += (size_t)slen;
        } else if (fn == 4u && wt == 0u) {
            uint64_t v = 0;
            if (!pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            loc->rack = (uint32_t)v;
        } else if ((fn == 5u || fn == 6u) && wt == 5u) {
            if (len - pos < 4u) {
                return false;
            }
            float f = ob_bits_to_f32(ob_read_u32_le(buf + pos));
            pos += 4u;
            if (fn == 5u) {
                loc->latitude = f;
            } else {
                loc->longitude = f;
            }
        } else {
            return false;
        }
    }
    return true;
}

static bool pb_decode_neighbor_view(const uint8_t *buf, size_t len, ob_neighbor_view_t *nb) {
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!pb_read_varint(buf, len, &pos, &tag)) {
            return false;
        }
        uint32_t fn = (uint32_t)(tag >> 3);
        uint32_t wt = (uint32_t)(tag & 7u);
        if (fn == 1u && wt == 0u) {
            uint64_t v = 0;
            if (!pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            nb->peer_asn = (uint32_t)v;
        } else if (fn == 2u && wt == 2u) {
            uint64_t slen = 0;
            if (!pb_read_varint(buf, len, &pos, &slen) || slen > len - pos ||
                !ob_valid_utf8(buf + pos, (size_t)slen)) {
                return false;
            }
            nb->router.data = (const char *)(buf + pos);
            nb->router.len = (size_t)slen;
            pos += (size_t)slen;
        } else if (fn == 3u && wt == 0u) {
            uint64_t v = 0;
            if (!pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            nb->latency_us = (uint32_t)v;
        } else if (fn == 4u && wt == 0u) {
            uint64_t v = 0;
            if (!pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            nb->established = (v != 0);
        } else {
            return false;
        }
    }
    return true;
}

static bool pb_decode_peer_update_view(const uint8_t *buf, size_t len, ob_arena_t *arena,
                                       ob_peer_update_view_t *out) {
    memset(out, 0, sizeof(*out));
    size_t pos = 0;
    size_t tags_cap = 0;
    size_t pref_cap = 0;
    size_t nb_cap = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!pb_read_varint(buf, len, &pos, &tag)) {
            return false;
        }
        uint32_t fn = (uint32_t)(tag >> 3);
        uint32_t wt = (uint32_t)(tag & 7u);
        switch (fn) {
        case 1u: {
            uint64_t v = 0;
            if (wt != 0u || !pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            out->asn = (uint32_t)v;
            break;
        }
        case 2u: {
            uint64_t slen = 0;
            if (wt != 2u || !pb_read_varint(buf, len, &pos, &slen) || slen > len - pos ||
                !ob_valid_utf8(buf + pos, (size_t)slen)) {
                return false;
            }
            out->router_id.data = (const char *)(buf + pos);
            out->router_id.len = (size_t)slen;
            pos += (size_t)slen;
            break;
        }
        case 3u: {
            uint64_t v = 0;
            if (wt != 0u || !pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            out->active = (v != 0);
            break;
        }
        case 4u: {
            uint64_t v = 0;
            if (wt != 0u || !pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            out->uptime_sec = v;
            break;
        }
        case 5u: {
            uint64_t v = 0;
            if (wt != 0u || !pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            out->rssi_dbm = (int32_t)ob_zigzag_decode(v);
            break;
        }
        case 6u:
            if (wt != 1u || len - pos < 8u) {
                return false;
            }
            out->cpu_load = ob_bits_to_f64(ob_read_u64_le(buf + pos));
            pos += 8u;
            break;
        case 7u: {
            uint64_t slen = 0;
            if (wt != 2u || !pb_read_varint(buf, len, &pos, &slen) || slen > len - pos ||
                !ob_valid_utf8(buf + pos, (size_t)slen)) {
                return false;
            }
            if (out->tags_len == tags_cap) {
                size_t ncap = tags_cap == 0 ? 4u : tags_cap * 2u;
                ob_str_view_t *next =
                    (ob_str_view_t *)ob_arena_alloc(arena, ncap * sizeof(ob_str_view_t), 8u);
                if (next == NULL) {
                    return false;
                }
                if (out->tags_len > 0) {
                    memcpy(next, out->tags, out->tags_len * sizeof(ob_str_view_t));
                }
                out->tags = next;
                tags_cap = ncap;
            }
            out->tags[out->tags_len].data = (const char *)(buf + pos);
            out->tags[out->tags_len].len = (size_t)slen;
            out->tags_len++;
            pos += (size_t)slen;
            break;
        }
        case 8u: {
            uint64_t blen = 0;
            if (wt != 2u || !pb_read_varint(buf, len, &pos, &blen) || blen > len - pos) {
                return false;
            }
            size_t end = pos + (size_t)blen;
            while (pos < end) {
                uint64_t v = 0;
                if (!pb_read_varint(buf, end, &pos, &v)) {
                    return false;
                }
                if (out->prefixes_len == pref_cap) {
                    size_t ncap = pref_cap == 0 ? 8u : pref_cap * 2u;
                    uint32_t *next = (uint32_t *)ob_arena_alloc(arena, ncap * sizeof(uint32_t), 4u);
                    if (next == NULL) {
                        return false;
                    }
                    if (out->prefixes_len > 0) {
                        memcpy(next, out->prefixes, out->prefixes_len * sizeof(uint32_t));
                    }
                    out->prefixes = next;
                    pref_cap = ncap;
                }
                out->prefixes[out->prefixes_len++] = (uint32_t)v;
            }
            break;
        }
        case 9u: {
            uint64_t blen = 0;
            if (wt != 2u || !pb_read_varint(buf, len, &pos, &blen) || blen > len - pos) {
                return false;
            }
            out->has_location = true;
            if (!pb_decode_location_view(buf + pos, (size_t)blen, &out->location)) {
                return false;
            }
            pos += (size_t)blen;
            break;
        }
        case 10u: {
            uint64_t blen = 0;
            if (wt != 2u || !pb_read_varint(buf, len, &pos, &blen) || blen > len - pos) {
                return false;
            }
            if (out->neighbors_len == nb_cap) {
                size_t ncap = nb_cap == 0 ? 4u : nb_cap * 2u;
                ob_neighbor_view_t *next = (ob_neighbor_view_t *)ob_arena_alloc(
                    arena, ncap * sizeof(ob_neighbor_view_t), 8u);
                if (next == NULL) {
                    return false;
                }
                if (out->neighbors_len > 0) {
                    memcpy(next, out->neighbors, out->neighbors_len * sizeof(ob_neighbor_view_t));
                }
                out->neighbors = next;
                nb_cap = ncap;
            }
            ob_neighbor_view_t *nb = &out->neighbors[out->neighbors_len++];
            memset(nb, 0, sizeof(*nb));
            if (!pb_decode_neighbor_view(buf + pos, (size_t)blen, nb)) {
                return false;
            }
            pos += (size_t)blen;
            break;
        }
        case 11u: {
            uint64_t v = 0;
            if (wt != 0u || !pb_read_varint(buf, len, &pos, &v)) {
                return false;
            }
            out->sequence = v;
            break;
        }
        default:
            return false;
        }
    }
    return true;
}

/* =========================================================================
 * JSON Codec for PeerUpdate
 * ========================================================================= */

static void js_append_escaped(ob_buf_t *out, const ob_str_t *s) {
    (void)ob_buf_push(out, '"');
    for (size_t i = 0; i < s->len; i++) {
        unsigned char c = (unsigned char)s->data[i];
        if (c == '"' || c == '\\') {
            (void)ob_buf_push(out, '\\');
            (void)ob_buf_push(out, c);
        } else {
            (void)ob_buf_push(out, c);
        }
    }
    (void)ob_buf_push(out, '"');
}

static void js_append_u64(ob_buf_t *out, uint64_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%" PRIu64, v);
    (void)ob_buf_append(out, tmp, (size_t)n);
}

static void js_append_i32(ob_buf_t *out, int32_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%" PRId32, v);
    (void)ob_buf_append(out, tmp, (size_t)n);
}

static void js_encode_peer_update(const ob_peer_update_t *p, ob_buf_t *out) {
    char fbuf[64];
    (void)ob_buf_append_str(out, "{\"asn\":");
    js_append_u64(out, p->asn);
    (void)ob_buf_append_str(out, ",\"router_id\":");
    js_append_escaped(out, &p->router_id);
    (void)ob_buf_append_str(out, ",\"active\":");
    (void)ob_buf_append_str(out, p->active ? "true" : "false");
    (void)ob_buf_append_str(out, ",\"uptime_sec\":");
    js_append_u64(out, p->uptime_sec);
    (void)ob_buf_append_str(out, ",\"rssi_dbm\":");
    js_append_i32(out, p->rssi_dbm);
    (void)ob_buf_append_str(out, ",\"cpu_load\":");
    int fn = snprintf(fbuf, sizeof(fbuf), "%.17g", p->cpu_load);
    (void)ob_buf_append(out, fbuf, (size_t)fn);
    (void)ob_buf_append_str(out, ",\"tags\":[");
    for (size_t i = 0; i < p->tags_len; i++) {
        if (i > 0) {
            (void)ob_buf_push(out, ',');
        }
        js_append_escaped(out, &p->tags[i]);
    }
    (void)ob_buf_append_str(out, "],\"prefixes\":[");
    for (size_t i = 0; i < p->prefixes_len; i++) {
        if (i > 0) {
            (void)ob_buf_push(out, ',');
        }
        js_append_u64(out, p->prefixes[i]);
    }
    (void)ob_buf_append_str(out, "],\"location\":{\"region\":");
    js_append_escaped(out, &p->location.region);
    (void)ob_buf_append_str(out, ",\"datacenter\":");
    js_append_escaped(out, &p->location.datacenter);
    (void)ob_buf_append_str(out, ",\"city\":");
    js_append_escaped(out, &p->location.city);
    (void)ob_buf_append_str(out, ",\"rack\":");
    js_append_u64(out, p->location.rack);
    (void)ob_buf_append_str(out, ",\"latitude\":");
    fn = snprintf(fbuf, sizeof(fbuf), "%.9g", (double)p->location.latitude);
    (void)ob_buf_append(out, fbuf, (size_t)fn);
    (void)ob_buf_append_str(out, ",\"longitude\":");
    fn = snprintf(fbuf, sizeof(fbuf), "%.9g", (double)p->location.longitude);
    (void)ob_buf_append(out, fbuf, (size_t)fn);
    (void)ob_buf_append_str(out, "},\"neighbors\":[");
    for (size_t i = 0; i < p->neighbors_len; i++) {
        if (i > 0) {
            (void)ob_buf_push(out, ',');
        }
        (void)ob_buf_append_str(out, "{\"peer_asn\":");
        js_append_u64(out, p->neighbors[i].peer_asn);
        (void)ob_buf_append_str(out, ",\"router\":");
        js_append_escaped(out, &p->neighbors[i].router);
        (void)ob_buf_append_str(out, ",\"latency_us\":");
        js_append_u64(out, p->neighbors[i].latency_us);
        (void)ob_buf_append_str(out, ",\"established\":");
        (void)ob_buf_append_str(out, p->neighbors[i].established ? "true}" : "false}");
    }
    (void)ob_buf_append_str(out, "],\"sequence\":");
    js_append_u64(out, p->sequence);
    (void)ob_buf_push(out, '}');
}

typedef struct js_cur {
    const char *s;
    size_t len;
    size_t pos;
} js_cur_t;

static void jc_ws(js_cur_t *c) {
    while (c->pos < c->len && (c->s[c->pos] == ' ' || c->s[c->pos] == '\n' ||
                               c->s[c->pos] == '\r' || c->s[c->pos] == '\t')) {
        c->pos++;
    }
}

static bool jc_expect(js_cur_t *c, char ch) {
    jc_ws(c);
    if (c->pos >= c->len || c->s[c->pos] != ch) {
        return false;
    }
    c->pos++;
    return true;
}

static bool jc_read_str_slice(js_cur_t *c, const char **ptr, size_t *slen) {
    if (!jc_expect(c, '"')) {
        return false;
    }
    size_t start = c->pos;
    while (c->pos < c->len && c->s[c->pos] != '"') {
        if (c->s[c->pos] == '\\') {
            c->pos += 2u;
        } else {
            c->pos++;
        }
    }
    if (c->pos >= c->len) {
        return false;
    }
    *ptr = c->s + start;
    *slen = c->pos - start;
    c->pos++;
    return true;
}

static bool jc_read_str_alloc(js_cur_t *c, ob_str_t *dst) {
    const char *p = NULL;
    size_t slen = 0;
    if (!jc_read_str_slice(c, &p, &slen)) {
        return false;
    }
    return pb_set_str(dst, (const uint8_t *)p, slen);
}

static bool jc_read_u64(js_cur_t *c, uint64_t *out) {
    jc_ws(c);
    char *endp = NULL;
    *out = (uint64_t)strtoull(c->s + c->pos, &endp, 10);
    if (endp == c->s + c->pos) {
        return false;
    }
    c->pos = (size_t)(endp - c->s);
    return true;
}

static bool jc_read_i32(js_cur_t *c, int32_t *out) {
    jc_ws(c);
    char *endp = NULL;
    *out = (int32_t)strtol(c->s + c->pos, &endp, 10);
    if (endp == c->s + c->pos) {
        return false;
    }
    c->pos = (size_t)(endp - c->s);
    return true;
}

static bool jc_read_f64(js_cur_t *c, double *out) {
    jc_ws(c);
    char *endp = NULL;
    *out = strtod(c->s + c->pos, &endp);
    if (endp == c->s + c->pos) {
        return false;
    }
    c->pos = (size_t)(endp - c->s);
    return true;
}

static bool jc_read_bool(js_cur_t *c, bool *out) {
    jc_ws(c);
    if (c->pos + 4u <= c->len && memcmp(c->s + c->pos, "true", 4u) == 0) {
        c->pos += 4u;
        *out = true;
        return true;
    }
    if (c->pos + 5u <= c->len && memcmp(c->s + c->pos, "false", 5u) == 0) {
        c->pos += 5u;
        *out = false;
        return true;
    }
    return false;
}

static bool js_decode_peer_update(const uint8_t *buf, size_t len, ob_peer_update_t *out) {
    memset(out, 0, sizeof(*out));
    js_cur_t c = {(const char *)buf, len, 0};
    if (!jc_expect(&c, '{')) {
        return false;
    }
    for (;;) {
        jc_ws(&c);
        if (c.pos < c.len && c.s[c.pos] == '}') {
            c.pos++;
            return true;
        }
        const char *k = NULL;
        size_t klen = 0;
        if (!jc_read_str_slice(&c, &k, &klen) || !jc_expect(&c, ':')) {
            ob_peer_update_free(out);
            return false;
        }
        if (klen == 3u && memcmp(k, "asn", 3u) == 0) {
            uint64_t v = 0;
            if (!jc_read_u64(&c, &v)) {
                ob_peer_update_free(out);
                return false;
            }
            out->asn = (uint32_t)v;
        } else if (klen == 9u && memcmp(k, "router_id", 9u) == 0) {
            if (!jc_read_str_alloc(&c, &out->router_id)) {
                ob_peer_update_free(out);
                return false;
            }
        } else if (klen == 6u && memcmp(k, "active", 6u) == 0) {
            if (!jc_read_bool(&c, &out->active)) {
                ob_peer_update_free(out);
                return false;
            }
        } else if (klen == 10u && memcmp(k, "uptime_sec", 10u) == 0) {
            if (!jc_read_u64(&c, &out->uptime_sec)) {
                ob_peer_update_free(out);
                return false;
            }
        } else if (klen == 8u && memcmp(k, "rssi_dbm", 8u) == 0) {
            if (!jc_read_i32(&c, &out->rssi_dbm)) {
                ob_peer_update_free(out);
                return false;
            }
        } else if (klen == 8u && memcmp(k, "cpu_load", 8u) == 0) {
            if (!jc_read_f64(&c, &out->cpu_load)) {
                ob_peer_update_free(out);
                return false;
            }
        } else if (klen == 4u && memcmp(k, "tags", 4u) == 0) {
            if (!jc_expect(&c, '[')) {
                ob_peer_update_free(out);
                return false;
            }
            size_t cap = 0;
            jc_ws(&c);
            if (c.pos < c.len && c.s[c.pos] == ']') {
                c.pos++;
            } else {
                for (;;) {
                    if (out->tags_len == cap) {
                        cap = cap == 0 ? 8u : cap * 2u;
                        out->tags = (ob_str_t *)realloc(out->tags, cap * sizeof(ob_str_t));
                    }
                    out->tags[out->tags_len].data = NULL;
                    out->tags[out->tags_len].len = 0;
                    if (!jc_read_str_alloc(&c, &out->tags[out->tags_len++])) {
                        ob_peer_update_free(out);
                        return false;
                    }
                    jc_ws(&c);
                    if (c.pos < c.len && c.s[c.pos] == ']') {
                        c.pos++;
                        break;
                    }
                    if (!jc_expect(&c, ',')) {
                        ob_peer_update_free(out);
                        return false;
                    }
                }
            }
        } else if (klen == 8u && memcmp(k, "prefixes", 8u) == 0) {
            if (!jc_expect(&c, '[')) {
                ob_peer_update_free(out);
                return false;
            }
            size_t cap = 0;
            jc_ws(&c);
            if (c.pos < c.len && c.s[c.pos] == ']') {
                c.pos++;
            } else {
                for (;;) {
                    uint64_t v = 0;
                    if (!jc_read_u64(&c, &v)) {
                        ob_peer_update_free(out);
                        return false;
                    }
                    if (out->prefixes_len == cap) {
                        cap = cap == 0 ? 8u : cap * 2u;
                        out->prefixes = (uint32_t *)realloc(out->prefixes, cap * sizeof(uint32_t));
                    }
                    out->prefixes[out->prefixes_len++] = (uint32_t)v;
                    jc_ws(&c);
                    if (c.pos < c.len && c.s[c.pos] == ']') {
                        c.pos++;
                        break;
                    }
                    if (!jc_expect(&c, ',')) {
                        ob_peer_update_free(out);
                        return false;
                    }
                }
            }
        } else if (klen == 8u && memcmp(k, "location", 8u) == 0) {
            out->has_location = true;
            if (!jc_expect(&c, '{')) {
                ob_peer_update_free(out);
                return false;
            }
            for (;;) {
                jc_ws(&c);
                if (c.pos < c.len && c.s[c.pos] == '}') {
                    c.pos++;
                    break;
                }
                const char *lk = NULL;
                size_t lklen = 0;
                if (!jc_read_str_slice(&c, &lk, &lklen) || !jc_expect(&c, ':')) {
                    ob_peer_update_free(out);
                    return false;
                }
                if (lklen == 6u && memcmp(lk, "region", 6u) == 0) {
                    if (!jc_read_str_alloc(&c, &out->location.region)) {
                        ob_peer_update_free(out);
                        return false;
                    }
                } else if (lklen == 10u && memcmp(lk, "datacenter", 10u) == 0) {
                    if (!jc_read_str_alloc(&c, &out->location.datacenter)) {
                        ob_peer_update_free(out);
                        return false;
                    }
                } else if (lklen == 4u && memcmp(lk, "city", 4u) == 0) {
                    if (!jc_read_str_alloc(&c, &out->location.city)) {
                        ob_peer_update_free(out);
                        return false;
                    }
                } else if (lklen == 4u && memcmp(lk, "rack", 4u) == 0) {
                    uint64_t v = 0;
                    if (!jc_read_u64(&c, &v)) {
                        ob_peer_update_free(out);
                        return false;
                    }
                    out->location.rack = (uint32_t)v;
                } else if (lklen == 8u && memcmp(lk, "latitude", 8u) == 0) {
                    double d = 0.0;
                    if (!jc_read_f64(&c, &d)) {
                        ob_peer_update_free(out);
                        return false;
                    }
                    out->location.latitude = (float)d;
                } else if (lklen == 9u && memcmp(lk, "longitude", 9u) == 0) {
                    double d = 0.0;
                    if (!jc_read_f64(&c, &d)) {
                        ob_peer_update_free(out);
                        return false;
                    }
                    out->location.longitude = (float)d;
                } else {
                    ob_peer_update_free(out);
                    return false;
                }
                jc_ws(&c);
                if (c.pos < c.len && c.s[c.pos] == ',') {
                    c.pos++;
                }
            }
        } else if (klen == 9u && memcmp(k, "neighbors", 9u) == 0) {
            if (!jc_expect(&c, '[')) {
                ob_peer_update_free(out);
                return false;
            }
            size_t cap = 0;
            jc_ws(&c);
            if (c.pos < c.len && c.s[c.pos] == ']') {
                c.pos++;
            } else {
                for (;;) {
                    if (out->neighbors_len == cap) {
                        cap = cap == 0 ? 8u : cap * 2u;
                        out->neighbors =
                            (ob_neighbor_t *)realloc(out->neighbors, cap * sizeof(ob_neighbor_t));
                    }
                    ob_neighbor_t *nb = &out->neighbors[out->neighbors_len++];
                    memset(nb, 0, sizeof(*nb));
                    if (!jc_expect(&c, '{')) {
                        ob_peer_update_free(out);
                        return false;
                    }
                    for (;;) {
                        jc_ws(&c);
                        if (c.pos < c.len && c.s[c.pos] == '}') {
                            c.pos++;
                            break;
                        }
                        const char *nk = NULL;
                        size_t nklen = 0;
                        if (!jc_read_str_slice(&c, &nk, &nklen) || !jc_expect(&c, ':')) {
                            ob_peer_update_free(out);
                            return false;
                        }
                        if (nklen == 8u && memcmp(nk, "peer_asn", 8u) == 0) {
                            uint64_t v = 0;
                            if (!jc_read_u64(&c, &v)) {
                                ob_peer_update_free(out);
                                return false;
                            }
                            nb->peer_asn = (uint32_t)v;
                        } else if (nklen == 6u && memcmp(nk, "router", 6u) == 0) {
                            if (!jc_read_str_alloc(&c, &nb->router)) {
                                ob_peer_update_free(out);
                                return false;
                            }
                        } else if (nklen == 10u && memcmp(nk, "latency_us", 10u) == 0) {
                            uint64_t v = 0;
                            if (!jc_read_u64(&c, &v)) {
                                ob_peer_update_free(out);
                                return false;
                            }
                            nb->latency_us = (uint32_t)v;
                        } else if (nklen == 11u && memcmp(nk, "established", 11u) == 0) {
                            if (!jc_read_bool(&c, &nb->established)) {
                                ob_peer_update_free(out);
                                return false;
                            }
                        } else {
                            ob_peer_update_free(out);
                            return false;
                        }
                        jc_ws(&c);
                        if (c.pos < c.len && c.s[c.pos] == ',') {
                            c.pos++;
                        }
                    }
                    jc_ws(&c);
                    if (c.pos < c.len && c.s[c.pos] == ']') {
                        c.pos++;
                        break;
                    }
                    if (!jc_expect(&c, ',')) {
                        ob_peer_update_free(out);
                        return false;
                    }
                }
            }
        } else if (klen == 8u && memcmp(k, "sequence", 8u) == 0) {
            if (!jc_read_u64(&c, &out->sequence)) {
                ob_peer_update_free(out);
                return false;
            }
        } else {
            ob_peer_update_free(out);
            return false;
        }
        jc_ws(&c);
        if (c.pos < c.len && c.s[c.pos] == ',') {
            c.pos++;
        }
    }
}

static bool jc_read_str_view(js_cur_t *c, ob_str_view_t *dst) {
    const char *p = NULL;
    size_t slen = 0;
    if (!jc_read_str_slice(c, &p, &slen) || !ob_valid_utf8((const uint8_t *)p, slen)) {
        return false;
    }
    dst->data = p;
    dst->len = slen;
    return true;
}

static bool js_decode_peer_update_view(const uint8_t *buf, size_t len, ob_arena_t *arena,
                                       ob_peer_update_view_t *out) {
    memset(out, 0, sizeof(*out));
    js_cur_t c = {(const char *)buf, len, 0};
    if (!jc_expect(&c, '{')) {
        return false;
    }
    for (;;) {
        jc_ws(&c);
        if (c.pos < c.len && c.s[c.pos] == '}') {
            c.pos++;
            return true;
        }
        const char *k = NULL;
        size_t klen = 0;
        if (!jc_read_str_slice(&c, &k, &klen) || !jc_expect(&c, ':')) {
            return false;
        }
        if (klen == 3u && memcmp(k, "asn", 3u) == 0) {
            uint64_t v = 0;
            if (!jc_read_u64(&c, &v)) {
                return false;
            }
            out->asn = (uint32_t)v;
        } else if (klen == 9u && memcmp(k, "router_id", 9u) == 0) {
            if (!jc_read_str_view(&c, &out->router_id)) {
                return false;
            }
        } else if (klen == 6u && memcmp(k, "active", 6u) == 0) {
            if (!jc_read_bool(&c, &out->active)) {
                return false;
            }
        } else if (klen == 10u && memcmp(k, "uptime_sec", 10u) == 0) {
            if (!jc_read_u64(&c, &out->uptime_sec)) {
                return false;
            }
        } else if (klen == 8u && memcmp(k, "rssi_dbm", 8u) == 0) {
            if (!jc_read_i32(&c, &out->rssi_dbm)) {
                return false;
            }
        } else if (klen == 8u && memcmp(k, "cpu_load", 8u) == 0) {
            if (!jc_read_f64(&c, &out->cpu_load)) {
                return false;
            }
        } else if (klen == 4u && memcmp(k, "tags", 4u) == 0) {
            if (!jc_expect(&c, '[')) {
                return false;
            }
            size_t cap = 0;
            jc_ws(&c);
            if (c.pos < c.len && c.s[c.pos] == ']') {
                c.pos++;
            } else {
                for (;;) {
                    if (out->tags_len == cap) {
                        size_t ncap = cap == 0 ? 4u : cap * 2u;
                        ob_str_view_t *next = (ob_str_view_t *)ob_arena_alloc(
                            arena, ncap * sizeof(ob_str_view_t), 8u);
                        if (next == NULL) {
                            return false;
                        }
                        if (out->tags_len > 0) {
                            memcpy(next, out->tags, out->tags_len * sizeof(ob_str_view_t));
                        }
                        out->tags = next;
                        cap = ncap;
                    }
                    if (!jc_read_str_view(&c, &out->tags[out->tags_len++])) {
                        return false;
                    }
                    jc_ws(&c);
                    if (c.pos < c.len && c.s[c.pos] == ']') {
                        c.pos++;
                        break;
                    }
                    if (!jc_expect(&c, ',')) {
                        return false;
                    }
                }
            }
        } else if (klen == 8u && memcmp(k, "prefixes", 8u) == 0) {
            if (!jc_expect(&c, '[')) {
                return false;
            }
            size_t cap = 0;
            jc_ws(&c);
            if (c.pos < c.len && c.s[c.pos] == ']') {
                c.pos++;
            } else {
                for (;;) {
                    uint64_t v = 0;
                    if (!jc_read_u64(&c, &v)) {
                        return false;
                    }
                    if (out->prefixes_len == cap) {
                        size_t ncap = cap == 0 ? 8u : cap * 2u;
                        uint32_t *next =
                            (uint32_t *)ob_arena_alloc(arena, ncap * sizeof(uint32_t), 4u);
                        if (next == NULL) {
                            return false;
                        }
                        if (out->prefixes_len > 0) {
                            memcpy(next, out->prefixes, out->prefixes_len * sizeof(uint32_t));
                        }
                        out->prefixes = next;
                        cap = ncap;
                    }
                    out->prefixes[out->prefixes_len++] = (uint32_t)v;
                    jc_ws(&c);
                    if (c.pos < c.len && c.s[c.pos] == ']') {
                        c.pos++;
                        break;
                    }
                    if (!jc_expect(&c, ',')) {
                        return false;
                    }
                }
            }
        } else if (klen == 8u && memcmp(k, "location", 8u) == 0) {
            out->has_location = true;
            if (!jc_expect(&c, '{')) {
                return false;
            }
            for (;;) {
                jc_ws(&c);
                if (c.pos < c.len && c.s[c.pos] == '}') {
                    c.pos++;
                    break;
                }
                const char *lk = NULL;
                size_t lklen = 0;
                if (!jc_read_str_slice(&c, &lk, &lklen) || !jc_expect(&c, ':')) {
                    return false;
                }
                if (lklen == 6u && memcmp(lk, "region", 6u) == 0) {
                    if (!jc_read_str_view(&c, &out->location.region)) {
                        return false;
                    }
                } else if (lklen == 10u && memcmp(lk, "datacenter", 10u) == 0) {
                    if (!jc_read_str_view(&c, &out->location.datacenter)) {
                        return false;
                    }
                } else if (lklen == 4u && memcmp(lk, "city", 4u) == 0) {
                    if (!jc_read_str_view(&c, &out->location.city)) {
                        return false;
                    }
                } else if (lklen == 4u && memcmp(lk, "rack", 4u) == 0) {
                    uint64_t v = 0;
                    if (!jc_read_u64(&c, &v)) {
                        return false;
                    }
                    out->location.rack = (uint32_t)v;
                } else if (lklen == 8u && memcmp(lk, "latitude", 8u) == 0) {
                    double d = 0.0;
                    if (!jc_read_f64(&c, &d)) {
                        return false;
                    }
                    out->location.latitude = (float)d;
                } else if (lklen == 9u && memcmp(lk, "longitude", 9u) == 0) {
                    double d = 0.0;
                    if (!jc_read_f64(&c, &d)) {
                        return false;
                    }
                    out->location.longitude = (float)d;
                } else {
                    return false;
                }
                jc_ws(&c);
                if (c.pos < c.len && c.s[c.pos] == ',') {
                    c.pos++;
                }
            }
        } else if (klen == 9u && memcmp(k, "neighbors", 9u) == 0) {
            if (!jc_expect(&c, '[')) {
                return false;
            }
            size_t cap = 0;
            jc_ws(&c);
            if (c.pos < c.len && c.s[c.pos] == ']') {
                c.pos++;
            } else {
                for (;;) {
                    if (out->neighbors_len == cap) {
                        size_t ncap = cap == 0 ? 4u : cap * 2u;
                        ob_neighbor_view_t *next = (ob_neighbor_view_t *)ob_arena_alloc(
                            arena, ncap * sizeof(ob_neighbor_view_t), 8u);
                        if (next == NULL) {
                            return false;
                        }
                        if (out->neighbors_len > 0) {
                            memcpy(next, out->neighbors,
                                   out->neighbors_len * sizeof(ob_neighbor_view_t));
                        }
                        out->neighbors = next;
                        cap = ncap;
                    }
                    ob_neighbor_view_t *nb = &out->neighbors[out->neighbors_len++];
                    memset(nb, 0, sizeof(*nb));
                    if (!jc_expect(&c, '{')) {
                        return false;
                    }
                    for (;;) {
                        jc_ws(&c);
                        if (c.pos < c.len && c.s[c.pos] == '}') {
                            c.pos++;
                            break;
                        }
                        const char *nk = NULL;
                        size_t nklen = 0;
                        if (!jc_read_str_slice(&c, &nk, &nklen) || !jc_expect(&c, ':')) {
                            return false;
                        }
                        if (nklen == 8u && memcmp(nk, "peer_asn", 8u) == 0) {
                            uint64_t v = 0;
                            if (!jc_read_u64(&c, &v)) {
                                return false;
                            }
                            nb->peer_asn = (uint32_t)v;
                        } else if (nklen == 6u && memcmp(nk, "router", 6u) == 0) {
                            if (!jc_read_str_view(&c, &nb->router)) {
                                return false;
                            }
                        } else if (nklen == 10u && memcmp(nk, "latency_us", 10u) == 0) {
                            uint64_t v = 0;
                            if (!jc_read_u64(&c, &v)) {
                                return false;
                            }
                            nb->latency_us = (uint32_t)v;
                        } else if (nklen == 11u && memcmp(nk, "established", 11u) == 0) {
                            if (!jc_read_bool(&c, &nb->established)) {
                                return false;
                            }
                        } else {
                            return false;
                        }
                        jc_ws(&c);
                        if (c.pos < c.len && c.s[c.pos] == ',') {
                            c.pos++;
                        }
                    }
                    jc_ws(&c);
                    if (c.pos < c.len && c.s[c.pos] == ']') {
                        c.pos++;
                        break;
                    }
                    if (!jc_expect(&c, ',')) {
                        return false;
                    }
                }
            }
        } else if (klen == 8u && memcmp(k, "sequence", 8u) == 0) {
            if (!jc_read_u64(&c, &out->sequence)) {
                return false;
            }
        } else {
            return false;
        }
        jc_ws(&c);
        if (c.pos < c.len && c.s[c.pos] == ',') {
            c.pos++;
        }
    }
}

/* =========================================================================
 * Benchmark Harness & Metadata Detection
 * ========================================================================= */

typedef void (*bench_fn_t)(void *ctx);

typedef struct bench_result {
    const char *name;
    int64_t ns_per_op;
    int64_t ops_per_sec;
    size_t wire_bytes;
    bool highlight;
    bool baseline;
} bench_result_t;

typedef struct bench_category {
    const char *id;
    const char *title;
    bench_result_t results[3];
    size_t count;
} bench_category_t;

static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da < db) ? -1 : (da > db) ? 1 : 0;
}

static bench_result_t run_bench(const char *name, bench_fn_t fn, void *ctx, bool highlight,
                                bool baseline, size_t wire_bytes) {
    /* Warmup */
    for (int i = 0; i < 64; i++) {
        fn(ctx);
    }
    /* Calibrate batch size targeting >= 35 ms per sample */
    size_t iters = 128u;
    for (;;) {
        uint64_t t0 = now_ns();
        for (size_t i = 0; i < iters; i++) {
            fn(ctx);
        }
        uint64_t dt = now_ns() - t0;
        if (dt >= 35000000ULL || iters >= 5000000u) {
            break;
        }
        iters *= 2u;
    }

    double samples[7];
    for (int s = 0; s < 7; s++) {
        uint64_t t0 = now_ns();
        for (size_t i = 0; i < iters; i++) {
            fn(ctx);
        }
        uint64_t dt = now_ns() - t0;
        samples[s] = (double)dt / (double)iters;
    }
    qsort(samples, 7u, sizeof(double), cmp_double);
    double med = samples[3];
    if (med < 1.0) {
        med = 1.0;
    }

    bench_result_t r;
    r.name = name;
    r.ns_per_op = (int64_t)(med + 0.5);
    r.ops_per_sec = (int64_t)(1000000000.0 / med + 0.5);
    r.wire_bytes = wire_bytes;
    r.highlight = highlight;
    r.baseline = baseline;
    return r;
}

static void detect_runtime(char *buf, size_t cap) {
#if defined(__apple_build_version__)
    snprintf(buf, cap, "Apple Clang %d.%d.%d (C99 Native Extension)", __clang_major__,
             __clang_minor__, __clang_patchlevel__);
#elif defined(__clang__)
    snprintf(buf, cap, "Clang %d.%d.%d (C99 Native Extension)", __clang_major__, __clang_minor__,
             __clang_patchlevel__);
#elif defined(__GNUC__)
    snprintf(buf, cap, "GCC %d.%d.%d (C99 Native Extension)", __GNUC__, __GNUC_MINOR__,
             __GNUC_PATCHLEVEL__);
#else
    snprintf(buf, cap, "C99 Native Extension");
#endif
}

static void detect_cpu(char *buf, size_t cap) {
#ifdef __APPLE__
    size_t sz = cap;
    if (sysctlbyname("machdep.cpu.brand_string", buf, &sz, NULL, 0) == 0 && sz > 0) {
        buf[cap - 1u] = '\0';
        return;
    }
#elif defined(__linux__)
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (f != NULL) {
        char line[256];
        while (fgets(line, (int)sizeof(line), f) != NULL) {
            if (strncmp(line, "model name", 10u) == 0) {
                char *colon = strchr(line, ':');
                if (colon != NULL) {
                    colon++;
                    while (*colon == ' ' || *colon == '\t') {
                        colon++;
                    }
                    size_t n = strlen(colon);
                    while (n > 0 && (colon[n - 1u] == '\n' || colon[n - 1u] == '\r')) {
                        n--;
                    }
                    if (n >= cap) {
                        n = cap - 1u;
                    }
                    memcpy(buf, colon, n);
                    buf[n] = '\0';
                    fclose(f);
                    return;
                }
            }
        }
        fclose(f);
    }
#endif
    snprintf(buf, cap, "Unknown CPU");
}

static const char *detect_platform(void) {
#if defined(__APPLE__)
    return "darwin";
#elif defined(__linux__)
    return "linux";
#elif defined(_WIN32)
    return "windows";
#else
    return "unknown";
#endif
}

static const char *detect_arch(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    return "amd64";
#else
    return "unknown";
#endif
}

/* =========================================================================
 * Benchmark Operation Callbacks
 * ========================================================================= */

typedef struct bench_ctx {
    const ob_peer_update_t *sample;
    const ob_peer_update_t *shifted;
    ob_buf_t omni_bytes;
    ob_buf_t pb_bytes;
    ob_buf_t json_bytes;
    ob_buf_t r32_omni;
    ob_buf_t r32_pb;
    ob_buf_t r32_json;
    ob_str_t grown_dc;
    ob_buf_t grown_dc_field;
    ob_buf_t scratch;
} bench_ctx_t;

static void op_encode_omni(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_buf_reset(&c->scratch);
    (void)ob_peer_update_encode(c->sample, false, &c->scratch);
    sink_buf(&c->scratch);
}

static void op_encode_pb(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_buf_reset(&c->scratch);
    pb_encode_peer_update(c->sample, &c->scratch);
    sink_buf(&c->scratch);
}

static void op_encode_json(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_buf_reset(&c->scratch);
    js_encode_peer_update(c->sample, &c->scratch);
    sink_buf(&c->scratch);
}

static void op_decode_omni(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    uint8_t stack_mem[1024];
    ob_arena_t arena;
    ob_arena_init(&arena, stack_mem, sizeof(stack_mem));
    ob_peer_update_view_t m;
    if (ob_peer_update_decode_view(c->omni_bytes.data, c->omni_bytes.len, &arena, &m) != OB_OK) {
        abort();
    }
    sink_u64(peer_view_digest_light(&m));
    if (arena.overflow_len > 0) {
        ob_arena_free(&arena);
    }
}

static void op_decode_pb(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    uint8_t stack_mem[1024];
    ob_arena_t arena;
    ob_arena_init(&arena, stack_mem, sizeof(stack_mem));
    ob_peer_update_view_t m;
    if (!pb_decode_peer_update_view(c->pb_bytes.data, c->pb_bytes.len, &arena, &m)) {
        abort();
    }
    sink_u64(peer_view_digest_light(&m));
    if (arena.overflow_len > 0) {
        ob_arena_free(&arena);
    }
}

static void op_decode_json(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    uint8_t stack_mem[1024];
    ob_arena_t arena;
    ob_arena_init(&arena, stack_mem, sizeof(stack_mem));
    ob_peer_update_view_t m;
    if (!js_decode_peer_update_view(c->json_bytes.data, c->json_bytes.len, &arena, &m)) {
        abort();
    }
    sink_u64(peer_view_digest_light(&m));
    if (arena.overflow_len > 0) {
        ob_arena_free(&arena);
    }
}

static void op_lookup_omni(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    const uint8_t *loc = NULL;
    size_t loc_len = 0;
    const uint8_t *city = NULL;
    size_t city_len = 0;
    if (!ob_opaque_get_submsg(c->omni_bytes.data, c->omni_bytes.len, 9u, &loc, &loc_len) ||
        !ob_opaque_get_string(loc, loc_len, 3u, &city, &city_len) || city_len != 9u ||
        memcmp(city, "Frankfurt", 9u) != 0) {
        abort();
    }
    sink_u64((uint64_t)city_len ^ (uint64_t)city[0]);
}

static void op_lookup_pb(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    uint8_t stack_mem[1024];
    ob_arena_t arena;
    ob_arena_init(&arena, stack_mem, sizeof(stack_mem));
    ob_peer_update_view_t m;
    if (!pb_decode_peer_update_view(c->pb_bytes.data, c->pb_bytes.len, &arena, &m) ||
        !m.has_location || m.location.city.len != 9u ||
        memcmp(m.location.city.data, "Frankfurt", 9u) != 0) {
        abort();
    }
    sink_u64((uint64_t)m.location.city.len ^ (uint64_t)m.location.city.data[0]);
    if (arena.overflow_len > 0) {
        ob_arena_free(&arena);
    }
}

static void op_lookup_json(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    uint8_t stack_mem[1024];
    ob_arena_t arena;
    ob_arena_init(&arena, stack_mem, sizeof(stack_mem));
    ob_peer_update_view_t m;
    if (!js_decode_peer_update_view(c->json_bytes.data, c->json_bytes.len, &arena, &m) ||
        !m.has_location || m.location.city.len != 9u ||
        memcmp(m.location.city.data, "Frankfurt", 9u) != 0) {
        abort();
    }
    sink_u64((uint64_t)m.location.city.len ^ (uint64_t)m.location.city.data[0]);
    if (arena.overflow_len > 0) {
        ob_arena_free(&arena);
    }
}

static void op_mutate_seq_omni(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_opaque_field_t f_loc;
    ob_opaque_field_t f_seq;
    bool has_loc = false;
    bool has_seq = false;
    bool dup_seq = false;
    if (!ob_opaque_find_two(c->omni_bytes.data, c->omni_bytes.len, 9u, &f_loc, &has_loc, 11u,
                            &f_seq, &has_seq, &dup_seq) ||
        !has_loc || f_loc.wire_type != OB_WIRE_SUBMSG || !has_seq ||
        f_seq.wire_type != OB_WIRE_UINT) {
        abort();
    }
    uint64_t loc_len = 0;
    ob_status_t err = OB_OK;
    size_t lvn = ob_varint_decode(c->omni_bytes.data + f_loc.payload_offset,
                                  f_loc.end_offset - f_loc.payload_offset, &loc_len, &err);
    const uint8_t *city = NULL;
    size_t city_len = 0;
    uint64_t seq = 0;
    if (lvn == 0 ||
        !ob_opaque_get_string(c->omni_bytes.data + f_loc.payload_offset + lvn, (size_t)loc_len, 3u,
                              &city, &city_len) ||
        city_len != 9u || memcmp(city, "Frankfurt", 9u) != 0 ||
        ob_varint_decode(c->omni_bytes.data + f_seq.payload_offset,
                         f_seq.end_offset - f_seq.payload_offset, &seq, &err) == 0) {
        abort();
    }
    uint8_t repl[12];
    size_t rlen = ob_varint_encode((11u << 4) | OB_WIRE_UINT, repl);
    rlen += ob_varint_encode(seq + 1ULL, repl + rlen);
    ob_buf_reset(&c->scratch);
    if (!dup_seq) {
        size_t tail = c->omni_bytes.len - f_seq.end_offset;
        (void)ob_buf_reserve(&c->scratch, f_seq.tag_offset + rlen + tail);
        memcpy(c->scratch.data, c->omni_bytes.data, f_seq.tag_offset);
        memcpy(c->scratch.data + f_seq.tag_offset, repl, rlen);
        if (tail > 0) {
            memcpy(c->scratch.data + f_seq.tag_offset + rlen, c->omni_bytes.data + f_seq.end_offset,
                   tail);
        }
        c->scratch.len = f_seq.tag_offset + rlen + tail;
    } else if (ob_opaque_splice(c->omni_bytes.data, c->omni_bytes.len, 11u, repl, rlen,
                                &c->scratch) != OB_OK) {
        abort();
    }
    sink_buf(&c->scratch);
}

static void op_mutate_seq_pb(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_peer_update_t m;
    if (!pb_decode_peer_update(c->pb_bytes.data, c->pb_bytes.len, &m) || !m.has_location ||
        m.location.city.len != 9u || memcmp(m.location.city.data, "Frankfurt", 9u) != 0) {
        abort();
    }
    m.sequence += 1ULL;
    ob_buf_reset(&c->scratch);
    pb_encode_peer_update(&m, &c->scratch);
    sink_buf(&c->scratch);
    ob_peer_update_free(&m);
}

static void op_mutate_seq_json(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_peer_update_t m;
    if (!js_decode_peer_update(c->json_bytes.data, c->json_bytes.len, &m) || !m.has_location ||
        m.location.city.len != 9u || memcmp(m.location.city.data, "Frankfurt", 9u) != 0) {
        abort();
    }
    m.sequence += 1ULL;
    ob_buf_reset(&c->scratch);
    js_encode_peer_update(&m, &c->scratch);
    sink_buf(&c->scratch);
    ob_peer_update_free(&m);
}

static void op_shift_omni(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_buf_reset(&c->scratch);
    (void)ob_peer_update_encode(c->shifted, false, &c->scratch);
    sink_buf(&c->scratch);
}

static void op_shift_pb(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_buf_reset(&c->scratch);
    pb_encode_peer_update(c->shifted, &c->scratch);
    sink_buf(&c->scratch);
}

static void op_shift_json(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_buf_reset(&c->scratch);
    js_encode_peer_update(c->shifted, &c->scratch);
    sink_buf(&c->scratch);
}

static void op_grow_omni(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_buf_reset(&c->scratch);
    if (ob_opaque_splice_submsg_field(c->r32_omni.data, c->r32_omni.len, 9u, 2u,
                                      c->grown_dc_field.data, c->grown_dc_field.len,
                                      &c->scratch) != OB_OK) {
        abort();
    }
    sink_buf(&c->scratch);
}

static void op_grow_pb(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_peer_update_t m;
    if (!pb_decode_peer_update(c->r32_pb.data, c->r32_pb.len, &m) || !m.has_location) {
        abort();
    }
    free(m.location.datacenter.data);
    m.location.datacenter = make_str(c->grown_dc.data);
    ob_buf_reset(&c->scratch);
    pb_encode_peer_update(&m, &c->scratch);
    sink_buf(&c->scratch);
    ob_peer_update_free(&m);
}

static void op_grow_json(void *v) {
    bench_ctx_t *c = (bench_ctx_t *)v;
    ob_peer_update_t m;
    if (!js_decode_peer_update(c->r32_json.data, c->r32_json.len, &m) || !m.has_location) {
        abort();
    }
    free(m.location.datacenter.data);
    m.location.datacenter = make_str(c->grown_dc.data);
    ob_buf_reset(&c->scratch);
    js_encode_peer_update(&m, &c->scratch);
    sink_buf(&c->scratch);
    ob_peer_update_free(&m);
}

int main(void) {
    ob_peer_update_t sample = create_sample_peer_update();
    ob_peer_update_t shifted = create_sample_peer_update();
    free(shifted.location.datacenter.data);
    shifted.location.datacenter.len = 20480u;
    shifted.location.datacenter.data = (char *)malloc(20481u);
    memset(shifted.location.datacenter.data, 'd', 20480u);
    shifted.location.datacenter.data[20480] = '\0';

    free(shifted.neighbors[0].router.data);
    shifted.neighbors[0].router.len = 18432u;
    shifted.neighbors[0].router.data = (char *)malloc(18433u);
    memset(shifted.neighbors[0].router.data, 'n', 18432u);
    shifted.neighbors[0].router.data[18432] = '\0';

    ob_peer_update_t r32 = create_peer_update_32_neighbors();

    bench_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.sample = &sample;
    ctx.shifted = &shifted;
    ob_buf_init(&ctx.omni_bytes);
    ob_buf_init(&ctx.pb_bytes);
    ob_buf_init(&ctx.json_bytes);
    ob_buf_init(&ctx.r32_omni);
    ob_buf_init(&ctx.r32_pb);
    ob_buf_init(&ctx.r32_json);
    ob_buf_init(&ctx.scratch);

    ctx.grown_dc.len = 20480u;
    ctx.grown_dc.data = (char *)malloc(20481u);
    memset(ctx.grown_dc.data, 'd', 20480u);
    ctx.grown_dc.data[20480] = '\0';
    ob_buf_init(&ctx.grown_dc_field);
    (void)ob_buf_append_tag(&ctx.grown_dc_field, 2u, OB_WIRE_STRING);
    (void)ob_buf_append_string_payload(&ctx.grown_dc_field, ctx.grown_dc.data, ctx.grown_dc.len);

    (void)ob_peer_update_encode(&sample, false, &ctx.omni_bytes);
    pb_encode_peer_update(&sample, &ctx.pb_bytes);
    js_encode_peer_update(&sample, &ctx.json_bytes);

    (void)ob_peer_update_encode(&r32, false, &ctx.r32_omni);
    pb_encode_peer_update(&r32, &ctx.r32_pb);
    js_encode_peer_update(&r32, &ctx.r32_json);

    /* Verify exact cross-format round-trip checksum equivalence */
    uint64_t want_csum = peer_checksum(&sample);
    ob_peer_update_t check;
    if (ob_peer_update_decode(ctx.omni_bytes.data, ctx.omni_bytes.len, &check) != OB_OK ||
        peer_checksum(&check) != want_csum) {
        fprintf(stderr, "bench_gm: OmniBuf round-trip checksum mismatch\n");
        return 1;
    }
    ob_peer_update_free(&check);
    if (!pb_decode_peer_update(ctx.pb_bytes.data, ctx.pb_bytes.len, &check) ||
        peer_checksum(&check) != want_csum) {
        fprintf(stderr, "bench_gm: Protobuf round-trip checksum mismatch\n");
        return 1;
    }
    ob_peer_update_free(&check);
    if (!js_decode_peer_update(ctx.json_bytes.data, ctx.json_bytes.len, &check) ||
        peer_checksum(&check) != want_csum) {
        fprintf(stderr, "bench_gm: JSON round-trip checksum mismatch\n");
        return 1;
    }
    ob_peer_update_free(&check);

    /* Verify exact cross-format zero-copy view checksum equivalence across all 3 codecs */
    {
        uint8_t vbuf[1024];
        ob_arena_t va;
        ob_peer_update_view_t v;
        ob_arena_init(&va, vbuf, sizeof(vbuf));
        if (ob_peer_update_decode_view(ctx.omni_bytes.data, ctx.omni_bytes.len, &va, &v) != OB_OK ||
            peer_view_checksum(&v) != want_csum) {
            fprintf(stderr, "bench_gm: OmniBuf view checksum mismatch\n");
            return 1;
        }
        ob_arena_reset(&va);
        if (!pb_decode_peer_update_view(ctx.pb_bytes.data, ctx.pb_bytes.len, &va, &v) ||
            peer_view_checksum(&v) != want_csum) {
            fprintf(stderr, "bench_gm: Protobuf view checksum mismatch\n");
            return 1;
        }
        ob_arena_reset(&va);
        if (!js_decode_peer_update_view(ctx.json_bytes.data, ctx.json_bytes.len, &va, &v) ||
            peer_view_checksum(&v) != want_csum) {
            fprintf(stderr, "bench_gm: JSON view checksum mismatch\n");
            return 1;
        }
        ob_arena_free(&va);
    }

    /* Measure shifted and grown wire sizes + verify grown checksum */
    ob_buf_t s_omni, s_pb, s_js;
    ob_buf_init(&s_omni);
    ob_buf_init(&s_pb);
    ob_buf_init(&s_js);
    (void)ob_peer_update_encode(&shifted, false, &s_omni);
    pb_encode_peer_update(&shifted, &s_pb);
    js_encode_peer_update(&shifted, &s_js);

    op_grow_omni(&ctx);
    size_t g_omni_len = ctx.scratch.len;
    op_grow_pb(&ctx);
    size_t g_pb_len = ctx.scratch.len;
    op_grow_json(&ctx);
    size_t g_js_len = ctx.scratch.len;

    char runtime[128];
    char cpu[128];
    detect_runtime(runtime, sizeof(runtime));
    detect_cpu(cpu, sizeof(cpu));

    printf("OmniBuf-GameMaker Benchmark Suite (%s / %s-%s / %s)\n", runtime, detect_platform(),
           detect_arch(), cpu);
    printf("Workload: PeerUpdate (OmniBuf = %zuB, Protobuf = %zuB, JSON = %zuB)\n",
           ctx.omni_bytes.len, ctx.pb_bytes.len, ctx.json_bytes.len);

    bench_category_t cats[6];
    cats[0].id = "encode";
    cats[0].title = "Full Message Encode Speed";
    cats[0].count = 3u;
    cats[0].results[0] =
        run_bench("OmniBuf (GameMaker C99)", op_encode_omni, &ctx, true, true, ctx.omni_bytes.len);
    cats[0].results[1] =
        run_bench("Protobuf (LEB128 Wire)", op_encode_pb, &ctx, false, false, ctx.pb_bytes.len);
    cats[0].results[2] = run_bench("JSON", op_encode_json, &ctx, false, false, ctx.json_bytes.len);

    cats[1].id = "decode";
    cats[1].title = "Full Message Decode Speed";
    cats[1].count = 3u;
    cats[1].results[0] = run_bench("OmniBuf (GameMaker C99)", op_decode_omni, &ctx, true, true, 0);
    cats[1].results[1] = run_bench("Protobuf (LEB128 Wire)", op_decode_pb, &ctx, false, false, 0);
    cats[1].results[2] = run_bench("JSON", op_decode_json, &ctx, false, false, 0);

    cats[2].id = "lookup_city";
    cats[2].title = "Read a Single Nested Field";
    cats[2].count = 3u;
    cats[2].results[0] = run_bench("OmniBuf (GameMaker C99)", op_lookup_omni, &ctx, true, true, 0);
    cats[2].results[1] = run_bench("Protobuf (LEB128 Wire)", op_lookup_pb, &ctx, false, false, 0);
    cats[2].results[2] = run_bench("JSON", op_lookup_json, &ctx, false, false, 0);

    cats[3].id = "mutate_sequence";
    cats[3].title = "Selective Single-Field Mutation";
    cats[3].count = 3u;
    cats[3].results[0] =
        run_bench("OmniBuf (GameMaker C99)", op_mutate_seq_omni, &ctx, true, true, 0);
    cats[3].results[1] =
        run_bench("Protobuf (LEB128 Wire)", op_mutate_seq_pb, &ctx, false, false, 0);
    cats[3].results[2] = run_bench("JSON", op_mutate_seq_json, &ctx, false, false, 0);

    cats[4].id = "encode_nested_shift";
    cats[4].title = "Large Embedded Message Encode";
    cats[4].count = 3u;
    cats[4].results[0] =
        run_bench("OmniBuf (GameMaker C99)", op_shift_omni, &ctx, true, true, s_omni.len);
    cats[4].results[1] =
        run_bench("Protobuf (LEB128 Wire)", op_shift_pb, &ctx, false, false, s_pb.len);
    cats[4].results[2] = run_bench("JSON", op_shift_json, &ctx, false, false, s_js.len);

    cats[5].id = "mutate_embedded_grow";
    cats[5].title = "Embedded Message Growth";
    cats[5].count = 3u;
    cats[5].results[0] =
        run_bench("OmniBuf (GameMaker C99)", op_grow_omni, &ctx, true, true, g_omni_len);
    cats[5].results[1] =
        run_bench("Protobuf (LEB128 Wire)", op_grow_pb, &ctx, false, false, g_pb_len);
    cats[5].results[2] = run_bench("JSON", op_grow_json, &ctx, false, false, g_js_len);

    for (size_t i = 0; i < 6u; i++) {
        printf("\n[%s] %s\n", cats[i].id, cats[i].title);
        for (size_t j = 0; j < cats[i].count; j++) {
            printf("  %-28s %8" PRId64 " ns/op  %10" PRId64 " ops/s", cats[i].results[j].name,
                   cats[i].results[j].ns_per_op, cats[i].results[j].ops_per_sec);
            if (cats[i].results[j].wire_bytes > 0) {
                printf("  (%zuB)", cats[i].results[j].wire_bytes);
            }
            printf("\n");
        }
    }

#ifdef OMNIBUF_GM_BENCH_JSON_PATH
    const char *out_path = OMNIBUF_GM_BENCH_JSON_PATH;
#else
    const char *out_path = "testdata/benchmarks.json";
#endif
    FILE *fp = fopen(out_path, "wb");
    if (fp == NULL) {
        fprintf(stderr, "bench_gm: failed to open %s for writing\n", out_path);
        return 1;
    }
    fprintf(fp, "{\n");
    fprintf(fp, "  \"language\": \"gamemaker\",\n");
    fprintf(fp, "  \"runtime\": \"%s\",\n", runtime);
    fprintf(fp, "  \"platform\": \"%s\",\n", detect_platform());
    fprintf(fp, "  \"arch\": \"%s\",\n", detect_arch());
    fprintf(fp, "  \"cpu\": \"%s\",\n", cpu);
    fprintf(fp, "  \"workload\": \"PeerUpdate\",\n");
    fprintf(fp, "  \"categories\": [\n");
    for (size_t i = 0; i < 6u; i++) {
        fprintf(fp, "    {\n");
        fprintf(fp, "      \"id\": \"%s\",\n", cats[i].id);
        fprintf(fp, "      \"title\": \"%s\",\n", cats[i].title);
        fprintf(fp, "      \"unit\": \"ns\",\n");
        fprintf(fp, "      \"results\": [\n");
        for (size_t j = 0; j < cats[i].count; j++) {
            const bench_result_t *r = &cats[i].results[j];
            fprintf(fp, "        {\n");
            fprintf(fp, "          \"name\": \"%s\",\n", r->name);
            fprintf(fp, "          \"nsPerOp\": %" PRId64 ",\n", r->ns_per_op);
            fprintf(fp, "          \"opsPerSec\": %" PRId64, r->ops_per_sec);
            if (r->wire_bytes > 0) {
                fprintf(fp, ",\n          \"wireBytes\": %zu", r->wire_bytes);
            }
            if (r->highlight) {
                fprintf(fp, ",\n          \"highlight\": true");
            }
            if (r->baseline) {
                fprintf(fp, ",\n          \"baseline\": true");
            }
            fprintf(fp, "\n        }%s\n", (j + 1u < cats[i].count) ? "," : "");
        }
        fprintf(fp, "      ]\n");
        fprintf(fp, "    }%s\n", (i + 1u < 6u) ? "," : "");
    }
    fprintf(fp, "  ]\n");
    fprintf(fp, "}\n");
    fclose(fp);
    printf("\nWrote %s\n", out_path);

    ob_buf_free(&s_omni);
    ob_buf_free(&s_pb);
    ob_buf_free(&s_js);
    ob_buf_free(&ctx.omni_bytes);
    ob_buf_free(&ctx.pb_bytes);
    ob_buf_free(&ctx.json_bytes);
    ob_buf_free(&ctx.r32_omni);
    ob_buf_free(&ctx.r32_pb);
    ob_buf_free(&ctx.r32_json);
    ob_buf_free(&ctx.grown_dc_field);
    ob_buf_free(&ctx.scratch);
    free(ctx.grown_dc.data);
    ob_peer_update_free(&sample);
    ob_peer_update_free(&shifted);
    ob_peer_update_free(&r32);
    return 0;
}
