#include "omnibuf_gm.h"
#include "ob_simd.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_passed = 0;
static int g_failed = 0;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (cond) {                                                                                \
            g_passed++;                                                                            \
        } else {                                                                                   \
            g_failed++;                                                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

static void test_varint_and_zigzag(void) {
    const uint64_t vals[] = {0u,     1u,         127u,       128u,        16383u,
                             16384u, 536870911u, 536870912u, 4294967295u, UINT64_MAX};
    const size_t sizes[] = {1u, 1u, 1u, 2u, 2u, 4u, 4u, 9u, 9u, 9u};
    for (size_t i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
        uint8_t buf[9];
        size_t n = ob_varint_encode(vals[i], buf);
        CHECK(n == sizes[i]);
        CHECK(ob_varint_size(vals[i]) == sizes[i]);
        uint64_t out = 0;
        ob_status_t err = OB_OK;
        size_t dn = ob_varint_decode(buf, n, &out, &err);
        CHECK(dn == n);
        CHECK(err == OB_OK);
        CHECK(out == vals[i]);
    }

    /* Reserved varint prefixes (non-zero multiple of 8) MUST be rejected. */
    const uint8_t reserved[] = {0x08u, 0x10u, 0x18u, 0x80u, 0xF8u};
    for (size_t i = 0; i < sizeof(reserved); i++) {
        uint8_t buf[9] = {reserved[i], 0, 0, 0, 0, 0, 0, 0, 0};
        uint64_t out = 0;
        ob_status_t err = OB_OK;
        CHECK(ob_varint_decode(buf, sizeof(buf), &out, &err) == 0);
        CHECK(err == OB_ERR_RESERVED_VARINT);
    }

    /* Truncated varints */
    {
        uint8_t b2[1] = {0x02u};
        uint8_t b4[3] = {0x04u, 0x00u, 0x00u};
        uint8_t b9[8] = {0x00u, 1, 2, 3, 4, 5, 6, 7};
        uint64_t out = 0;
        ob_status_t err = OB_OK;
        CHECK(ob_varint_decode(b2, 1u, &out, &err) == 0 && err == OB_ERR_TRUNCATED);
        CHECK(ob_varint_decode(b4, 3u, &out, &err) == 0 && err == OB_ERR_TRUNCATED);
        CHECK(ob_varint_decode(b9, 8u, &out, &err) == 0 && err == OB_ERR_TRUNCATED);
    }

    /* ZigZag round-trip including extremes */
    const int64_t svals[] = {0, -1, 1, -2, 2, -62, INT32_MIN, INT32_MAX, INT64_MIN, INT64_MAX};
    for (size_t i = 0; i < sizeof(svals) / sizeof(svals[0]); i++) {
        uint64_t enc = ob_zigzag_encode(svals[i]);
        CHECK(ob_zigzag_decode(enc) == svals[i]);
    }
}

static void test_utf8_validation(void) {
    const uint8_t valid_ascii[] = "Hello, GameMaker!";
    const uint8_t valid_multi[] = "\xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xF0\x9F\x9A\x80";
    const uint8_t valid_nul[] = {'a', '\0', 'b'};
    CHECK(ob_valid_utf8(valid_ascii, sizeof(valid_ascii) - 1u));
    CHECK(ob_valid_utf8(valid_multi, sizeof(valid_multi) - 1u));
    CHECK(ob_valid_utf8(valid_nul, sizeof(valid_nul)));

    /* Overlong NUL, UTF-16 surrogate U+D800, > U+10FFFF, stray continuation */
    const uint8_t overlong[] = {0xC0u, 0x80u};
    const uint8_t surrogate[] = {0xEDu, 0xA0u, 0x80u};
    const uint8_t too_high[] = {0xF4u, 0x90u, 0x80u, 0x80u};
    const uint8_t stray[] = {0x80u};
    CHECK(!ob_valid_utf8(overlong, sizeof(overlong)));
    CHECK(!ob_valid_utf8(surrogate, sizeof(surrogate)));
    CHECK(!ob_valid_utf8(too_high, sizeof(too_high)));
    CHECK(!ob_valid_utf8(stray, sizeof(stray)));
}

static void test_container_backpatch_shift(void) {
    ob_buf_t b;
    ob_buf_init(&b);
    CHECK(ob_buf_append_tag(&b, 1u, OB_WIRE_SUBMSG));
    size_t lp = ob_buf_begin_container(&b);
    /* Write > 16383 bytes to force 2B -> 4B container length shift */
    uint8_t *big = (uint8_t *)malloc(20000u);
    CHECK(big != NULL);
    memset(big, 'x', 20000u);
    CHECK(ob_buf_append_tag(&b, 1u, OB_WIRE_STRING));
    CHECK(ob_buf_append_string_payload(&b, (const char *)big, 20000u));
    CHECK(ob_buf_end_container(&b, lp));
    free(big);

    ob_decode_state_t st;
    ob_decode_state_init(&st);
    CHECK(ob_validate_message(b.data, b.len, 0, &st) == OB_OK);

    const uint8_t *sub = NULL;
    size_t sub_len = 0;
    CHECK(ob_opaque_get_submsg(b.data, b.len, 1u, &sub, &sub_len));
    const uint8_t *sptr = NULL;
    size_t slen = 0;
    CHECK(ob_opaque_get_string(sub, sub_len, 1u, &sptr, &slen));
    CHECK(slen == 20000u && sptr[0] == 'x' && sptr[19999] == 'x');
    ob_buf_free(&b);
}

static void test_validation_rules(void) {
    ob_decode_state_t st;

    /* Depth 32 passes, depth 33 fails */
    ob_buf_t d32;
    ob_buf_init(&d32);
    ob_buf_t cur;
    ob_buf_init(&cur);
    for (int i = 0; i < 32; i++) {
        ob_buf_t next;
        ob_buf_init(&next);
        CHECK(ob_buf_append_tag(&next, 1u, OB_WIRE_SUBMSG));
        CHECK(ob_buf_append_bytes_payload(&next, cur.data, cur.len));
        ob_buf_free(&cur);
        cur = next;
    }
    ob_decode_state_init(&st);
    CHECK(ob_validate_message(cur.data, cur.len, 0, &st) == OB_OK);

    CHECK(ob_buf_append_tag(&d32, 1u, OB_WIRE_SUBMSG));
    CHECK(ob_buf_append_bytes_payload(&d32, cur.data, cur.len));
    ob_decode_state_init(&st);
    CHECK(ob_validate_message(d32.data, d32.len, 0, &st) == OB_ERR_DEPTH_EXCEEDED);
    ob_buf_free(&cur);
    ob_buf_free(&d32);

    /* Non-canonical bool byte (0x02) inside WireArray MUST fail */
    {
        ob_buf_t bad;
        ob_buf_init(&bad);
        CHECK(ob_buf_append_tag(&bad, 1u, OB_WIRE_ARRAY));
        size_t lp = ob_buf_begin_container(&bad);
        CHECK(ob_buf_push(&bad, OB_WIRE_BOOL_FALSE));
        CHECK(ob_buf_append_varint(&bad, 2u));
        CHECK(ob_buf_push(&bad, 1u));
        CHECK(ob_buf_push(&bad, 2u));
        CHECK(ob_buf_end_container(&bad, lp));
        ob_decode_state_init(&st);
        CHECK(ob_validate_message(bad.data, bad.len, 0, &st) == OB_ERR_INVALID_BOOL);
        ob_buf_free(&bad);
    }

    /* WireExtended len == 0 MUST fail; len >= 1 MUST pass validation */
    {
        ob_buf_t ext0;
        ob_buf_init(&ext0);
        CHECK(ob_buf_append_tag(&ext0, 1u, OB_WIRE_EXTENDED));
        CHECK(ob_buf_append_varint(&ext0, 0u));
        ob_decode_state_init(&st);
        CHECK(ob_validate_message(ext0.data, ext0.len, 0, &st) == OB_ERR_WIRE_EXTENDED);
        ob_buf_free(&ext0);

        ob_buf_t ext1;
        ob_buf_init(&ext1);
        CHECK(ob_buf_append_tag(&ext1, 1u, OB_WIRE_EXTENDED));
        CHECK(ob_buf_append_varint(&ext1, 1u));
        CHECK(ob_buf_push(&ext1, 0x42u));
        ob_decode_state_init(&st);
        CHECK(ob_validate_message(ext1.data, ext1.len, 0, &st) == OB_OK);
        ob_buf_free(&ext1);
    }
}

static void test_blind_and_json_bridge(void) {
    const char *src_json = "{\"active\":true,\"hp\":-42,\"name\":\"Knight\",\"pos\":{\"x\":12.5,"
                           "\"y\":-0},\"score\":9001}";
    ob_buf_t wire;
    ob_buf_init(&wire);
    CHECK(ob_blind_encode_json(src_json, strlen(src_json), true, &wire) == OB_OK);

    ob_decode_state_t st;
    ob_decode_state_init(&st);
    CHECK(ob_validate_message(wire.data, wire.len, 0, &st) == OB_OK);

    ob_buf_t js;
    ob_buf_init(&js);
    CHECK(ob_blind_decode_json(wire.data, wire.len, &js) == OB_OK);
    CHECK(ob_buf_push(&js, '\0'));
    CHECK(strcmp((const char *)js.data, src_json) == 0);

    ob_buf_free(&wire);
    ob_buf_free(&js);
}

static void test_opaque_lookup_and_splice(void) {
    ob_peer_update_t p;
    memset(&p, 0, sizeof(p));
    p.asn = 64512u;
    p.router_id.data = "edge-rtr-01";
    p.router_id.len = 11u;
    p.active = true;
    p.has_location = true;
    p.location.city.data = "Frankfurt";
    p.location.city.len = 9u;
    p.sequence = 42u;

    ob_buf_t wire;
    ob_buf_init(&wire);
    CHECK(ob_peer_update_encode(&p, false, &wire) == OB_OK);

    /* Opaque nested lookup for location.city */
    const uint8_t *loc_ptr = NULL;
    size_t loc_len = 0;
    CHECK(ob_opaque_get_submsg(wire.data, wire.len, 9u, &loc_ptr, &loc_len));
    const uint8_t *city_ptr = NULL;
    size_t city_len = 0;
    CHECK(ob_opaque_get_string(loc_ptr, loc_len, 3u, &city_ptr, &city_len));
    CHECK(city_len == 9u && memcmp(city_ptr, "Frankfurt", 9u) == 0);

    uint64_t seq = 0;
    CHECK(ob_opaque_get_u64(wire.data, wire.len, 11u, &seq) && seq == 42u);

    /* Splice field #11 sequence -> 9876543210 */
    ob_buf_t repl;
    ob_buf_init(&repl);
    CHECK(ob_buf_append_tag(&repl, 11u, OB_WIRE_UINT));
    CHECK(ob_buf_append_varint(&repl, 9876543210ULL));

    ob_buf_t spliced;
    ob_buf_init(&spliced);
    CHECK(ob_opaque_splice(wire.data, wire.len, 11u, repl.data, repl.len, &spliced) == OB_OK);

    ob_peer_update_t dec;
    CHECK(ob_peer_update_decode(spliced.data, spliced.len, &dec) == OB_OK);
    CHECK(dec.asn == 64512u);
    CHECK(dec.sequence == 9876543210ULL);
    CHECK(dec.has_location && dec.location.city.len == 9u &&
          memcmp(dec.location.city.data, "Frankfurt", 9u) == 0);

    ob_peer_update_free(&dec);
    ob_buf_free(&repl);
    ob_buf_free(&spliced);
    ob_buf_free(&wire);
}

static void test_gamemaker_ffi_abi(void) {
    CHECK(strcmp(omnibuf_gm_version(), OB_GM_VERSION) == 0);

    const char *input_json = "{\"level\":7,\"player\":\"Link\"}";
    /* Query size with out_cap == 0 */
    double req_size = omnibuf_gm_encode_blind_json(input_json, NULL, 0.0, 1.0);
    CHECK(req_size < 0.0);
    size_t needed = (size_t)(-req_size);
    CHECK(needed > 0);

    char *wire_buf = (char *)malloc(needed);
    CHECK(wire_buf != NULL);
    double written = omnibuf_gm_encode_blind_json(input_json, wire_buf, (double)needed, 1.0);
    CHECK(written == (double)needed);
    CHECK(omnibuf_gm_validate(wire_buf, written) == 1.0);
    CHECK(omnibuf_gm_last_error()[0] == '\0');

    const char *decoded_json = omnibuf_gm_decode_blind_json(wire_buf, written);
    CHECK(strcmp(decoded_json, input_json) == 0);

    char out_json[128];
    double jlen =
        omnibuf_gm_decode_blind_json_into(wire_buf, written, out_json, (double)sizeof(out_json));
    CHECK(jlen == (double)strlen(input_json));
    CHECK(strcmp(out_json, input_json) == 0);

    CHECK(omnibuf_gm_opaque_has_field(wire_buf, written, 1.0) == 1.0);
    CHECK(omnibuf_gm_opaque_field_wire_type(wire_buf, written, 1.0) == (double)OB_WIRE_UINT);
    CHECK(omnibuf_gm_opaque_field_offset(wire_buf, written, 1.0) > 0.0);

    /* Varint FFI round-trip */
    char vbuf[16];
    double vn = omnibuf_gm_varint_encode(16384.0, vbuf, (double)sizeof(vbuf));
    CHECK(vn == 4.0);
    CHECK(omnibuf_gm_varint_decode(vbuf, vn) == 16384.0);

    /* Splice field #1 via FFI */
    ob_buf_t repl;
    ob_buf_init(&repl);
    CHECK(ob_buf_append_tag(&repl, 1u, OB_WIRE_UINT));
    CHECK(ob_buf_append_varint(&repl, 99u));
    char spliced_buf[256];
    double slen =
        omnibuf_gm_opaque_splice(wire_buf, written, 1.0, (const char *)repl.data, (double)repl.len,
                                 spliced_buf, (double)sizeof(spliced_buf));
    CHECK(slen > 0.0);
    const char *spliced_json = omnibuf_gm_decode_blind_json(spliced_buf, slen);
    CHECK(strcmp(spliced_json, "{\"level\":99,\"player\":\"Link\"}") == 0);

    /* Invalid wire rejected cleanly with error string */
    const char bad_wire[1] = {0x08};
    CHECK(omnibuf_gm_validate(bad_wire, 1.0) == 0.0);
    CHECK(strlen(omnibuf_gm_last_error()) > 0);

    ob_buf_free(&repl);
    free(wire_buf);
}

static void test_simd_kernels(void) {
    /* 1. ob_is_ascii_simd across lengths 0..300 including NEON 256B/64B/16B & SWAR 8B */
    uint8_t buf[300];
    memset(buf, 'A', sizeof(buf));
    const size_t lens[] = {0u, 1u, 7u, 8u, 15u, 16u, 31u, 32u, 63u, 64u, 128u, 255u, 256u, 300u};
    for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
        size_t n = lens[i];
        CHECK(ob_is_ascii_simd(buf, n));
        if (n > 0) {
            buf[n - 1u] = 0x80u;
            CHECK(!ob_is_ascii_simd(buf, n));
            buf[n - 1u] = 'A';
        }
    }

    /* 2. ob_all_valid_bools_simd across lengths 0..300 */
    for (size_t i = 0; i < sizeof(buf); i++) {
        buf[i] = (uint8_t)(i & 1u);
    }
    for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
        size_t n = lens[i];
        CHECK(ob_all_valid_bools_simd(buf, n));
        if (n > 0) {
            buf[n - 1u] = 2u;
            CHECK(!ob_all_valid_bools_simd(buf, n));
            buf[n - 1u] = (uint8_t)((n - 1u) & 1u);
        }
    }

    /* 3. ob_encode_1b_varints_u32_simd + ob_validate_1b_varints_simd + ob_decode_1b_varints_u32_simd */
    uint32_t u32_in[80];
    uint32_t u32_out[80];
    uint8_t enc[80];
    for (size_t i = 0; i < 80u; i++) {
        u32_in[i] = (uint32_t)(i * 3u % 128u);
    }
    size_t enc_n = ob_encode_1b_varints_u32_simd(u32_in, 80u, enc);
    CHECK(enc_n == 80u);
    CHECK(ob_validate_1b_varints_simd(enc, 80u) == 80u);
    memset(u32_out, 0, sizeof(u32_out));
    CHECK(ob_decode_1b_varints_u32_simd(enc, u32_out, 80u) == 80u);
    CHECK(memcmp(u32_in, u32_out, sizeof(u32_in)) == 0);

    /* Break SIMD run midway at index 35 (value >= 128 -> multi-byte varint) */
    u32_in[35] = 200u;
    size_t partial_enc = ob_encode_1b_varints_u32_simd(u32_in, 80u, enc);
    CHECK(partial_enc >= 32u && partial_enc <= 35u);
    enc[35] = 0x02u;
    size_t partial_val = ob_validate_1b_varints_simd(enc, 80u);
    CHECK(partial_val >= 32u && partial_val <= 35u);

    /* 4. ob_decode_1b_varints_i32_simd (ZigZag signed 1-byte varints) */
    int32_t i32_want[40];
    int32_t i32_got[40];
    uint8_t i32_enc[40];
    for (size_t i = 0; i < 40u; i++) {
        int32_t sv = (int32_t)i - 20;
        i32_want[i] = sv;
        uint64_t zz = ob_zigzag_encode((int64_t)sv);
        i32_enc[i] = (uint8_t)((zz << 1) | 1u);
    }
    memset(i32_got, 0, sizeof(i32_got));
    CHECK(ob_decode_1b_varints_i32_simd(i32_enc, i32_got, 40u) == 40u);
    CHECK(memcmp(i32_want, i32_got, sizeof(i32_want)) == 0);

    /* 5. ob_opaque_splice_submsg_field (grow nested datacenter > 16 KiB) */
    ob_peer_update_t p;
    memset(&p, 0, sizeof(p));
    p.asn = 64512u;
    p.has_location = true;
    p.location.region.data = "eu-central-1";
    p.location.region.len = 12u;
    p.location.datacenter.data = "FR5";
    p.location.datacenter.len = 3u;
    p.location.city.data = "Frankfurt";
    p.location.city.len = 9u;
    p.sequence = 77u;

    ob_buf_t wire;
    ob_buf_init(&wire);
    CHECK(ob_peer_update_encode(&p, false, &wire) == OB_OK);

    ob_buf_t dc_repl;
    ob_buf_init(&dc_repl);
    char *big_dc = (char *)malloc(20480u);
    CHECK(big_dc != NULL);
    memset(big_dc, 'D', 20480u);
    CHECK(ob_buf_append_tag(&dc_repl, 2u, OB_WIRE_STRING));
    CHECK(ob_buf_append_string_payload(&dc_repl, big_dc, 20480u));

    ob_buf_t grown;
    ob_buf_init(&grown);
    CHECK(ob_opaque_splice_submsg_field(wire.data, wire.len, 9u, 2u, dc_repl.data, dc_repl.len,
                                        &grown) == OB_OK);
    ob_peer_update_t dec;
    CHECK(ob_peer_update_decode(grown.data, grown.len, &dec) == OB_OK);
    CHECK(dec.asn == 64512u && dec.sequence == 77u);
    CHECK(dec.has_location && dec.location.datacenter.len == 20480u &&
          memcmp(dec.location.datacenter.data, big_dc, 20480u) == 0);
    CHECK(dec.location.city.len == 9u && memcmp(dec.location.city.data, "Frankfurt", 9u) == 0);

    ob_peer_update_free(&dec);
    ob_buf_free(&grown);
    ob_buf_free(&dc_repl);
    ob_buf_free(&wire);
    free(big_dc);
}

static void test_zero_copy_view_and_arena(void) {
    ob_peer_update_t p;
    memset(&p, 0, sizeof(p));
    p.asn = 64512u;
    p.router_id.data = "edge-rtr-fra01.core.backbone.net";
    p.router_id.len = 32u;
    p.active = true;
    p.uptime_sec = 1849203ULL;
    p.rssi_dbm = -62;
    p.cpu_load = 0.42875;

    ob_str_t tags[4] = {{"tier1", 5u}, {"ebgp", 4u}, {"eu-central", 10u}, {"ixp-de-cix", 10u}};
    p.tags = tags;
    p.tags_len = 4u;

    uint32_t prefixes[6] = {1u, 42u, 127u, 128u, 167772160u, 3232235520u};
    p.prefixes = prefixes;
    p.prefixes_len = 6u;

    p.has_location = true;
    p.location.region.data = "eu-central-1";
    p.location.region.len = 12u;
    p.location.datacenter.data = "FRA-Equinix-FR5";
    p.location.datacenter.len = 15u;
    p.location.city.data = "Frankfurt";
    p.location.city.len = 9u;
    p.location.rack = 42u;
    p.location.latitude = 50.1109f;
    p.location.longitude = 8.6821f;

    ob_neighbor_t nbs[2] = {
        {3356u, {"ae0.fra1.level3.net", 19u}, 850u, true},
        {2914u, {"ae-12.r24.ntt.net", 17u}, 980u, false},
    };
    p.neighbors = nbs;
    p.neighbors_len = 2u;
    p.sequence = 9876543210ULL;

    /* 1. Canonical fast path with stack-backed arena (zero heap allocations) */
    ob_buf_t wire;
    ob_buf_init(&wire);
    CHECK(ob_peer_update_encode(&p, false, &wire) == OB_OK);

    uint8_t stack_mem[1024];
    ob_arena_t arena;
    ob_arena_init(&arena, stack_mem, sizeof(stack_mem));
    ob_peer_update_view_t view;
    CHECK(ob_peer_update_decode_view(wire.data, wire.len, &arena, &view) == OB_OK);
    CHECK(arena.overflow_len == 0u);
    CHECK(view.asn == 64512u);
    CHECK(view.router_id.len == 32u &&
          memcmp(view.router_id.data, "edge-rtr-fra01.core.backbone.net", 32u) == 0);
    CHECK(view.active && view.uptime_sec == 1849203ULL && view.rssi_dbm == -62);
    CHECK(ob_f64_to_bits(view.cpu_load) == ob_f64_to_bits(0.42875));
    CHECK(view.tags_len == 4u && view.tags[2].len == 10u &&
          memcmp(view.tags[2].data, "eu-central", 10u) == 0);
    CHECK(view.prefixes_len == 6u && view.prefixes[0] == 1u && view.prefixes[5] == 3232235520u);
    CHECK(view.has_location && view.location.city.len == 9u &&
          memcmp(view.location.city.data, "Frankfurt", 9u) == 0);
    CHECK(view.neighbors_len == 2u && view.neighbors[0].established &&
          !view.neighbors[1].established);
    CHECK(view.sequence == 9876543210ULL);
    /* Verify zero-copy pointer borrows directly into wire.data */
    CHECK((const uint8_t *)view.location.city.data >= wire.data &&
          (const uint8_t *)view.location.city.data < wire.data + wire.len);

    /* 2. Self-describing Field #0 triggers general fallback cleanly + tiny arena triggers overflow */
    ob_buf_t wire_sd;
    ob_buf_init(&wire_sd);
    CHECK(ob_peer_update_encode(&p, true, &wire_sd) == OB_OK);

    uint8_t tiny[32];
    ob_arena_t small_arena;
    ob_arena_init(&small_arena, tiny, sizeof(tiny));
    ob_peer_update_view_t view_sd;
    CHECK(ob_peer_update_decode_view(wire_sd.data, wire_sd.len, &small_arena, &view_sd) == OB_OK);
    CHECK(small_arena.overflow_len > 0u);
    CHECK(view_sd.asn == 64512u && view_sd.sequence == 9876543210ULL);
    CHECK(view_sd.has_location && view_sd.location.city.len == 9u &&
          memcmp(view_sd.location.city.data, "Frankfurt", 9u) == 0);

    ob_arena_free(&small_arena);
    ob_arena_free(&arena);
    ob_buf_free(&wire_sd);
    ob_buf_free(&wire);
}

int main(void) {
    test_varint_and_zigzag();
    test_utf8_validation();
    test_container_backpatch_shift();
    test_validation_rules();
    test_blind_and_json_bridge();
    test_opaque_lookup_and_splice();
    test_gamemaker_ffi_abi();
    test_simd_kernels();
    test_zero_copy_view_and_arena();

    printf("test_omnibuf_gm: %d assertions passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
