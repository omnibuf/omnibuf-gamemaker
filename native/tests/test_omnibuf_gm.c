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

static void test_blind_json_mixed_arrays(void) {
    ob_buf_t out;
    ob_buf_init(&out);

    const char *bad_cases[] = {
        "{\"a\":[\"str\",123]}", "{\"a\":[123,\"str\"]}", "{\"a\":[null]}",
        "{\"a\":[1,null]}",      "{\"a\":[true,1]}",      "{\"a\":[{\"x\":1},\"y\"]}",
        "{\"a\":[[\"x\",1]]}",
    };
    for (size_t i = 0; i < sizeof(bad_cases) / sizeof(bad_cases[0]); i++) {
        ob_buf_reset(&out);
        CHECK(ob_blind_encode_json(bad_cases[i], strlen(bad_cases[i]), false, &out) ==
              OB_ERR_INVALID_ARG);
    }

    /* Numeric promotions remain valid. */
    const char *ok_num = "{\"a\":[1,-2,3.5],\"b\":[-1,18446744073709551615]}";
    ob_buf_reset(&out);
    CHECK(ob_blind_encode_json(ok_num, strlen(ok_num), true, &out) == OB_OK);
    ob_buf_t js;
    ob_buf_init(&js);
    CHECK(ob_blind_decode_json(out.data, out.len, &js) == OB_OK);
    ob_buf_free(&js);
    ob_buf_free(&out);
}

static void test_split_arrays_and_arena_limits(void) {
    /* Build a packet with 1024 repeated 1-element Field #8 (prefixes) WireArray segments
     * and 256 repeated 1-element Field #7 (tags) WireArray segments. */
    ob_buf_t pkt;
    ob_buf_init(&pkt);
    for (uint32_t i = 0; i < 1024u; i++) {
        CHECK(ob_buf_append_tag(&pkt, 8u, OB_WIRE_ARRAY));
        size_t lp = ob_buf_begin_container(&pkt);
        CHECK(ob_buf_push(&pkt, OB_WIRE_UINT));
        CHECK(ob_buf_append_varint(&pkt, 1u));
        CHECK(ob_buf_append_varint(&pkt, i));
        CHECK(ob_buf_end_container(&pkt, lp));
    }
    for (uint32_t i = 0; i < 256u; i++) {
        CHECK(ob_buf_append_tag(&pkt, 7u, OB_WIRE_ARRAY));
        size_t lp = ob_buf_begin_container(&pkt);
        CHECK(ob_buf_push(&pkt, OB_WIRE_STRING));
        CHECK(ob_buf_append_varint(&pkt, 1u));
        CHECK(ob_buf_append_string_payload(&pkt, "t", 1u));
        CHECK(ob_buf_end_container(&pkt, lp));
    }

    /* Decode with tiny stack arena: geometric growth keeps overflow_bytes O(N), not O(N^2). */
    uint8_t tiny[16];
    ob_arena_t arena;
    ob_arena_init(&arena, tiny, sizeof(tiny));
    ob_peer_update_view_t view;
    CHECK(ob_peer_update_decode_view(pkt.data, pkt.len, &arena, &view) == OB_OK);
    CHECK(view.prefixes_len == 1024u);
    CHECK(view.prefixes[0] == 0u && view.prefixes[1023] == 1023u);
    CHECK(view.tags_len == 256u && view.tags[255].len == 1u && view.tags[255].data[0] == 't');
    /* Without geometric doubling, 1024 segments would allocate ~2 MiB for prefixes alone.
     * With doubling, total overflow is under 32 KiB. */
    CHECK(arena.overflow_bytes < 32u * 1024u);
    ob_arena_free(&arena);

    /* Also verify owned decoder handles split repeated segments cleanly. */
    ob_peer_update_t owned;
    CHECK(ob_peer_update_decode(pkt.data, pkt.len, &owned) == OB_OK);
    CHECK(owned.prefixes_len == 1024u && owned.prefixes[1023] == 1023u);
    CHECK(owned.tags_len == 256u && owned.tags[255].len == 1u);
    ob_peer_update_free(&owned);
    ob_buf_free(&pkt);

    /* Verify arena hard overflow cap rejects allocations beyond OB_ARENA_MAX_OVERFLOW_BYTES. */
    ob_arena_t cap_arena;
    ob_arena_init(&cap_arena, tiny, sizeof(tiny));
    CHECK(ob_arena_alloc(&cap_arena, OB_ARENA_MAX_OVERFLOW_BYTES + 1u, 8u) == NULL);
    CHECK(cap_arena.overflow_len == 0u && cap_arena.overflow_bytes == 0u);
    ob_arena_free(&cap_arena);

    /* Verify canonical fallback frees overflow blocks allocated before fallback. */
    ob_buf_t fb_pkt;
    ob_buf_init(&fb_pkt);
    /* Field 7 tags (16 items -> overflows tiny 16B stack arena during canonical fast path) */
    CHECK(ob_buf_append_tag(&fb_pkt, 7u, OB_WIRE_ARRAY));
    size_t lp = ob_buf_begin_container(&fb_pkt);
    CHECK(ob_buf_push(&fb_pkt, OB_WIRE_STRING));
    CHECK(ob_buf_append_varint(&fb_pkt, 16u));
    for (int i = 0; i < 16; i++) {
        CHECK(ob_buf_append_string_payload(&fb_pkt, "ok", 2u));
    }
    CHECK(ob_buf_end_container(&fb_pkt, lp));
    /* Trailing out-of-order Field 1 forces canonical view fast path to return false and fall back */
    CHECK(ob_buf_append_tag(&fb_pkt, 1u, OB_WIRE_UINT));
    CHECK(ob_buf_append_varint(&fb_pkt, 777u));

    ob_arena_t fb_arena;
    ob_arena_init(&fb_arena, tiny, sizeof(tiny));
    ob_peer_update_view_t fb_view;
    CHECK(ob_peer_update_decode_view(fb_pkt.data, fb_pkt.len, &fb_arena, &fb_view) == OB_OK);
    CHECK(fb_view.asn == 777u && fb_view.tags_len == 16u);
    /* Only the single fallback allocation should remain in overflow (not 2!). */
    CHECK(fb_arena.overflow_len == 1u);
    ob_arena_free(&fb_arena);
    ob_buf_free(&fb_pkt);
}

static void test_struct_limits_and_element_caps(void) {
    uint8_t dummy[1] = {0};
    uint8_t stack_buf[64];
    ob_arena_t arena;
    ob_arena_init(&arena, stack_buf, sizeof(stack_buf));

    ob_peer_update_t pu;
    ob_peer_update_view_t puv;
    ob_test_all_types_t tat;
    ob_tree_node_t tn;
    ob_nested_cluster_t nc;

    /* All 5 struct decoders enforce OB_MAX_MESSAGE_BYTES upfront. */
    size_t too_big = OB_MAX_MESSAGE_BYTES + 1u;
    CHECK(ob_peer_update_decode(dummy, too_big, &pu) == OB_ERR_LIMIT_EXCEEDED);
    CHECK(ob_peer_update_decode_view(dummy, too_big, &arena, &puv) == OB_ERR_LIMIT_EXCEEDED);
    CHECK(ob_test_all_types_decode(dummy, too_big, &tat) == OB_ERR_LIMIT_EXCEEDED);
    CHECK(ob_tree_node_decode(dummy, too_big, &tn) == OB_ERR_LIMIT_EXCEEDED);
    CHECK(ob_nested_cluster_decode(dummy, too_big, &nc) == OB_ERR_LIMIT_EXCEEDED);

    /* Canonical PeerUpdate fast paths enforce OB_MAX_TOTAL_ELEMENTS. */
    size_t elem_cnt = OB_MAX_TOTAL_ELEMENTS + 1u;
    size_t body_len = 1u + ob_varint_size((uint64_t)elem_cnt) + elem_cnt;
    size_t pkt_len = 2u + ob_varint_size((uint64_t)body_len) + body_len;
    uint8_t *big_pkt = (uint8_t *)malloc(pkt_len);
    CHECK(big_pkt != NULL);
    if (big_pkt != NULL) {
        uint8_t *p = big_pkt;
        /* Field 8 WireArray tag = {0x36, 0x02} */
        *p++ = 0x36u;
        *p++ = 0x02u;
        p += ob_varint_encode((uint64_t)body_len, p);
        *p++ = OB_WIRE_UINT;
        p += ob_varint_encode((uint64_t)elem_cnt, p);
        memset(p, 0x01, elem_cnt); /* 1-byte varint 0 */

        CHECK(ob_peer_update_decode(big_pkt, pkt_len, &pu) == OB_ERR_LIMIT_EXCEEDED);
        CHECK(ob_peer_update_decode_view(big_pkt, pkt_len, &arena, &puv) == OB_ERR_LIMIT_EXCEEDED);
        CHECK(arena.overflow_len == 0u);
        free(big_pkt);
    }
    ob_arena_free(&arena);
}

static void test_opaque_splice_submsg_hardening(void) {
    ob_buf_t out;
    ob_buf_init(&out);

    /* 1. NULL and overflow guards */
    uint8_t repl[2] = {0x21u, 0x03u}; /* field 1 uint = 1 */
    CHECK(ob_opaque_splice(NULL, 4u, 1u, repl, sizeof(repl), &out) == OB_ERR_INVALID_ARG);
    CHECK(ob_opaque_splice(repl, sizeof(repl), 1u, NULL, 4u, &out) == OB_ERR_INVALID_ARG);
    CHECK(ob_opaque_splice(repl, sizeof(repl), 1u, repl, SIZE_MAX, &out) == OB_ERR_OUT_OF_MEMORY);
    CHECK(ob_opaque_splice_submsg_field(NULL, 4u, 9u, 1u, repl, sizeof(repl), &out) ==
          OB_ERR_INVALID_ARG);
    CHECK(ob_opaque_splice_submsg_field(repl, sizeof(repl), 9u, 1u, repl, SIZE_MAX, &out) ==
          OB_ERR_OUT_OF_MEMORY);

    /* 2. Malformed inner submessage must fail instead of silently appending */
    ob_buf_t bad_pkt;
    ob_buf_init(&bad_pkt);
    CHECK(ob_buf_append_tag(&bad_pkt, 9u, OB_WIRE_SUBMSG));
    size_t lp = ob_buf_begin_container(&bad_pkt);
    /* Truncated string inside inner submessage: tag field 1 string (0x35), len=50 (0x65), 1 byte */
    CHECK(ob_buf_push(&bad_pkt, 0x35u));
    CHECK(ob_buf_append_varint(&bad_pkt, 50u));
    CHECK(ob_buf_push(&bad_pkt, 'x'));
    CHECK(ob_buf_end_container(&bad_pkt, lp));

    ob_buf_reset(&out);
    CHECK(ob_opaque_splice_submsg_field(bad_pkt.data, bad_pkt.len, 9u, 3u, repl, sizeof(repl),
                                        &out) == OB_ERR_TRUNCATED);
    ob_buf_free(&bad_pkt);

    /* 3. Duplicate occurrences of inner_fnum must all be stripped and replaced once */
    ob_buf_t dup_pkt;
    ob_buf_init(&dup_pkt);
    CHECK(ob_buf_append_tag(&dup_pkt, 9u, OB_WIRE_SUBMSG));
    size_t dlp = ob_buf_begin_container(&dup_pkt);
    CHECK(ob_buf_append_tag(&dup_pkt, 3u, OB_WIRE_STRING));
    CHECK(ob_buf_append_string_payload(&dup_pkt, "old1", 4u));
    CHECK(ob_buf_append_tag(&dup_pkt, 4u, OB_WIRE_UINT));
    CHECK(ob_buf_append_varint(&dup_pkt, 42u));
    CHECK(ob_buf_append_tag(&dup_pkt, 3u, OB_WIRE_STRING));
    CHECK(ob_buf_append_string_payload(&dup_pkt, "old2", 4u));
    CHECK(ob_buf_end_container(&dup_pkt, dlp));

    ob_buf_t new_f3;
    ob_buf_init(&new_f3);
    CHECK(ob_buf_append_tag(&new_f3, 3u, OB_WIRE_STRING));
    CHECK(ob_buf_append_string_payload(&new_f3, "fresh", 5u));

    ob_buf_reset(&out);
    CHECK(ob_opaque_splice_submsg_field(dup_pkt.data, dup_pkt.len, 9u, 3u, new_f3.data, new_f3.len,
                                        &out) == OB_OK);

    /* Verify field 3 occurs once with value "fresh" and field 4 is preserved. */
    const uint8_t *sub_ptr = NULL;
    size_t sub_len = 0;
    CHECK(ob_opaque_get_submsg(out.data, out.len, 9u, &sub_ptr, &sub_len));
    const uint8_t *str_ptr = NULL;
    size_t str_len = 0;
    CHECK(ob_opaque_get_string(sub_ptr, sub_len, 3u, &str_ptr, &str_len));
    CHECK(str_len == 5u && memcmp(str_ptr, "fresh", 5u) == 0);
    uint64_t f4 = 0;
    CHECK(ob_opaque_get_u64(sub_ptr, sub_len, 4u, &f4) && f4 == 42u);
    /* Verify "old1" and "old2" were both stripped. */
    size_t expected_inner_len = new_f3.len + 2u; /* new field 3 + field 4 (tag 0x81 + val 42) */
    CHECK(sub_len == expected_inner_len);

    ob_buf_free(&new_f3);
    ob_buf_free(&dup_pkt);
    ob_buf_free(&out);
}

static void test_ffi_varint_float_bounds(void) {
    char buf[16];
    CHECK(omnibuf_gm_varint_encode(NAN, buf, sizeof(buf)) < 0.0);
    CHECK(omnibuf_gm_varint_encode(INFINITY, buf, sizeof(buf)) < 0.0);
    CHECK(omnibuf_gm_varint_encode(-INFINITY, buf, sizeof(buf)) < 0.0);
    CHECK(omnibuf_gm_varint_encode(-1.0, buf, sizeof(buf)) < 0.0);
    CHECK(omnibuf_gm_varint_encode(18446744073709551616.0, buf, sizeof(buf)) < 0.0);
    CHECK(omnibuf_gm_varint_encode(1e30, buf, sizeof(buf)) < 0.0);

    /* Valid boundary values still encode cleanly. */
    CHECK(omnibuf_gm_varint_encode(0.0, buf, sizeof(buf)) == 1.0);
    CHECK(omnibuf_gm_varint_encode(18446744073709549568.0, buf, sizeof(buf)) == 9.0);
}

static void test_tree_node_depth_32_boundary(void) {
    /* Crucible regression 0496b18c0f86ef0b: 32 nested primary submessages (leaf id=1 at depth 32).
     * Decode succeeds (depth 32 <= MaxNestingDepth=32), but re-encoding TreeNode's non-omitempty
     * children/branches/labels containers at depth 33 must return OB_ERR_DEPTH_EXCEEDED. */
    static const uint8_t depth32_pkt[66] = {
        0x99, 0x81, 0x99, 0x7d, 0x99, 0x79, 0x99, 0x75, 0x99, 0x71, 0x99, 0x6d, 0x99, 0x69,
        0x99, 0x65, 0x99, 0x61, 0x99, 0x5d, 0x99, 0x59, 0x99, 0x55, 0x99, 0x51, 0x99, 0x4d,
        0x99, 0x49, 0x99, 0x45, 0x99, 0x41, 0x99, 0x3d, 0x99, 0x39, 0x99, 0x35, 0x99, 0x31,
        0x99, 0x2d, 0x99, 0x29, 0x99, 0x25, 0x99, 0x21, 0x99, 0x1d, 0x99, 0x19, 0x99, 0x15,
        0x99, 0x11, 0x99, 0x0d, 0x99, 0x09, 0x99, 0x05, 0x21, 0x03,
    };

    ob_tree_node_t tn32;
    CHECK(ob_tree_node_decode(depth32_pkt, sizeof(depth32_pkt), &tn32) == OB_OK);
    ob_buf_t out;
    ob_buf_init(&out);
    CHECK(ob_tree_node_encode(&tn32, false, &out) == OB_ERR_DEPTH_EXCEEDED);
    ob_tree_node_free(&tn32);

    /* Depth 31 (64 bytes): both decode and re-encode succeed, and output validates cleanly. */
    ob_tree_node_t tn31;
    CHECK(ob_tree_node_decode(depth32_pkt + 2, sizeof(depth32_pkt) - 2, &tn31) == OB_OK);
    ob_buf_reset(&out);
    CHECK(ob_tree_node_encode(&tn31, false, &out) == OB_OK);
    ob_decode_state_t st;
    ob_decode_state_init(&st);
    CHECK(ob_validate_message(out.data, out.len, 0u, &st) == OB_OK);
    ob_tree_node_free(&tn31);
    ob_buf_free(&out);
}

static void test_status_and_wire_primitives(void) {
    /* ob_status_string covers all known codes plus unknown fallback */
    for (int s = (int)OB_OK; s <= (int)OB_ERR_INVALID_ARG; s++) {
        const char *str = ob_status_string((ob_status_t)s);
        CHECK(str != NULL && str[0] != '\0');
    }
    CHECK(ob_status_string((ob_status_t)999) != NULL);

    /* Little-endian fixed-width and float bit helpers + ob_buf_append_* */
    ob_buf_t b;
    ob_buf_init(&b);
    CHECK(ob_buf_append_str(&b, "hi"));
    CHECK(ob_buf_append_u32_le(&b, 0x12345678u));
    CHECK(ob_buf_append_u64_le(&b, 0x0102030405060708ULL));
    CHECK(ob_buf_append_f32_le(&b, -3.25f));
    CHECK(ob_buf_append_f64_le(&b, 123.456));
    CHECK(b.len == 2u + 4u + 8u + 4u + 8u);
    CHECK(memcmp(b.data, "hi", 2u) == 0);
    CHECK(ob_read_u32_le(b.data + 2u) == 0x12345678u);
    CHECK(ob_read_u64_le(b.data + 6u) == 0x0102030405060708ULL);
    CHECK(ob_bits_to_f32(ob_read_u32_le(b.data + 14u)) == -3.25f);
    CHECK(ob_bits_to_f64(ob_read_u64_le(b.data + 18u)) == 123.456);
    CHECK(ob_f32_to_bits(ob_bits_to_f32(0x3F800000u)) == 0x3F800000u);
    CHECK(ob_f64_to_bits(ob_bits_to_f64(0x3FF0000000000000ULL)) == 0x3FF0000000000000ULL);
    ob_buf_free(&b);

    /* Map key/value wire type validity */
    CHECK(ob_is_valid_map_key_wt(OB_WIRE_UINT));
    CHECK(ob_is_valid_map_key_wt(OB_WIRE_SINT));
    CHECK(ob_is_valid_map_key_wt(OB_WIRE_STRING));
    CHECK(ob_is_valid_map_key_wt(OB_WIRE_FIXED32));
    CHECK(ob_is_valid_map_key_wt(OB_WIRE_FIXED64));
    CHECK(ob_is_valid_map_key_wt(OB_WIRE_SFIXED32));
    CHECK(ob_is_valid_map_key_wt(OB_WIRE_SFIXED64));
    CHECK(!ob_is_valid_map_key_wt(OB_WIRE_FLOAT32));
    CHECK(!ob_is_valid_map_key_wt(OB_WIRE_FLOAT64));
    CHECK(!ob_is_valid_map_key_wt(OB_WIRE_SUBMSG));
    CHECK(!ob_is_valid_map_key_wt(OB_WIRE_ARRAY));
    CHECK(!ob_is_valid_map_key_wt(OB_WIRE_MAP));
    CHECK(!ob_is_valid_map_key_wt(OB_WIRE_EXTENDED));
    CHECK(!ob_is_valid_map_key_wt(16u));

    CHECK(ob_is_valid_map_val_wt(OB_WIRE_UINT));
    CHECK(ob_is_valid_map_val_wt(OB_WIRE_STRING));
    CHECK(ob_is_valid_map_val_wt(OB_WIRE_SUBMSG));
    CHECK(ob_is_valid_map_val_wt(OB_WIRE_ARRAY));
    CHECK(ob_is_valid_map_val_wt(OB_WIRE_MAP));
    CHECK(ob_is_valid_map_val_wt(OB_WIRE_EXTENDED));
    CHECK(!ob_is_valid_map_val_wt(OB_WIRE_BOOL_TRUE));
    CHECK(!ob_is_valid_map_val_wt(16u));

    /* Array & Map header parsing (valid + malformed) */
    {
        uint8_t arr_ok[4] = {OB_WIRE_UINT, 0x05u, 0x01u, 0x03u}; /* count = 2, values 0, 1 */
        ob_array_hdr_t ah;
        CHECK(ob_parse_array_header(arr_ok, sizeof(arr_ok), &ah));
        CHECK(ah.elem_wt == OB_WIRE_UINT && ah.count == 2u && ah.body_pos == 2u);
        CHECK(!ob_parse_array_header(arr_ok, 0u, &ah));
        CHECK(!ob_parse_array_header(arr_ok, 1u, &ah));
        uint8_t arr_bad_wt[2] = {OB_WIRE_BOOL_TRUE, 0x01u};
        CHECK(!ob_parse_array_header(arr_bad_wt, sizeof(arr_bad_wt), &ah));

        uint8_t map_ok[5] = {OB_WIRE_STRING, OB_WIRE_UINT, 0x03u, 0x01u, 0x01u}; /* count = 1 */
        ob_map_hdr_t mh;
        CHECK(ob_parse_map_header(map_ok, sizeof(map_ok), &mh));
        CHECK(mh.key_wt == OB_WIRE_STRING && mh.val_wt == OB_WIRE_UINT && mh.count == 1u &&
              mh.body_pos == 3u);
        CHECK(!ob_parse_map_header(map_ok, 1u, &mh));
        uint8_t map_bad_key[3] = {OB_WIRE_FLOAT32, OB_WIRE_UINT, 0x03u};
        CHECK(!ob_parse_map_header(map_bad_key, sizeof(map_bad_key), &mh));
    }

    /* ob_skip_value_fast across wire types and truncation */
    {
        uint8_t f32[4] = {0, 0, 0, 0};
        uint8_t f64[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        size_t next = 0;
        CHECK(ob_skip_value_fast(f32, 0u, 0u, OB_WIRE_BOOL_TRUE, &next) == OB_OK && next == 0u);
        CHECK(ob_skip_value_fast(f32, 4u, 0u, OB_WIRE_FIXED32, &next) == OB_OK && next == 4u);
        CHECK(ob_skip_value_fast(f32, 3u, 0u, OB_WIRE_FIXED32, &next) == OB_ERR_TRUNCATED);
        CHECK(ob_skip_value_fast(f64, 8u, 0u, OB_WIRE_FLOAT64, &next) == OB_OK && next == 8u);
        CHECK(ob_skip_value_fast(f64, 7u, 0u, OB_WIRE_FIXED64, &next) == OB_ERR_TRUNCATED);
        uint8_t str_p[4] = {0x07u, 'a', 'b', 'c'}; /* len = 3 */
        CHECK(ob_skip_value_fast(str_p, 4u, 0u, OB_WIRE_STRING, &next) == OB_OK && next == 4u);
        CHECK(ob_skip_value_fast(str_p, 3u, 0u, OB_WIRE_STRING, &next) == OB_ERR_TRUNCATED);
    }
}

static void test_malformed_wire_validation(void) {
    ob_decode_state_t st;

    /* 1. Invalid Field #0 wire type (UINT instead of SUBMSG) */
    {
        ob_buf_t b;
        ob_buf_init(&b);
        CHECK(ob_buf_append_tag(&b, 0u, OB_WIRE_UINT));
        CHECK(ob_buf_append_varint(&b, 1u));
        ob_decode_state_init(&st);
        CHECK(ob_validate_message(b.data, b.len, 0u, &st) == OB_ERR_FIELD0_INVALID);
        ob_buf_free(&b);
    }

    /* 2. Field #0 containing non-string value */
    {
        ob_buf_t b;
        ob_buf_init(&b);
        CHECK(ob_buf_push(&b, OB_FIELD0_TAG_BYTE));
        size_t lp = ob_buf_begin_container(&b);
        CHECK(ob_buf_append_tag(&b, 1u, OB_WIRE_UINT));
        CHECK(ob_buf_append_varint(&b, 42u));
        CHECK(ob_buf_end_container(&b, lp));
        ob_decode_state_init(&st);
        CHECK(ob_validate_message(b.data, b.len, 0u, &st) == OB_ERR_FIELD0_INVALID);
        ob_buf_free(&b);
    }

    /* 3. Invalid UTF-8 in WireString */
    {
        ob_buf_t b;
        ob_buf_init(&b);
        CHECK(ob_buf_append_tag(&b, 1u, OB_WIRE_STRING));
        const char bad_utf8[2] = {(char)0xC0, (char)0x80};
        CHECK(ob_buf_append_string_payload(&b, bad_utf8, 2u));
        ob_decode_state_init(&st);
        CHECK(ob_validate_message(b.data, b.len, 0u, &st) == OB_ERR_INVALID_UTF8);
        ob_buf_free(&b);
    }

    /* 4. Trailing bytes inside WireArray container */
    {
        ob_buf_t b;
        ob_buf_init(&b);
        CHECK(ob_buf_append_tag(&b, 1u, OB_WIRE_ARRAY));
        size_t lp = ob_buf_begin_container(&b);
        CHECK(ob_buf_push(&b, OB_WIRE_UINT));
        CHECK(ob_buf_append_varint(&b, 1u)); /* count = 1 */
        CHECK(ob_buf_append_varint(&b, 7u));
        CHECK(ob_buf_push(&b, 0xFFu)); /* extra trailing byte */
        CHECK(ob_buf_end_container(&b, lp));
        ob_decode_state_init(&st);
        CHECK(ob_validate_message(b.data, b.len, 0u, &st) == OB_ERR_TRAILING_BYTES);
        ob_buf_free(&b);
    }

    /* 5. Invalid map key wire type inside WireMap */
    {
        ob_buf_t b;
        ob_buf_init(&b);
        CHECK(ob_buf_append_tag(&b, 1u, OB_WIRE_MAP));
        size_t lp = ob_buf_begin_container(&b);
        CHECK(ob_buf_push(&b, OB_WIRE_FLOAT64));
        CHECK(ob_buf_push(&b, OB_WIRE_UINT));
        CHECK(ob_buf_append_varint(&b, 0u));
        CHECK(ob_buf_end_container(&b, lp));
        ob_decode_state_init(&st);
        CHECK(ob_validate_message(b.data, b.len, 0u, &st) == OB_ERR_INVALID_CONTAINER);
        ob_buf_free(&b);
    }

    /* 6. Field number > OB_MAX_FIELD_NUM */
    {
        ob_buf_t b;
        ob_buf_init(&b);
        uint64_t bad_tag = (((uint64_t)OB_MAX_FIELD_NUM + 1ULL) << 4) | OB_WIRE_UINT;
        CHECK(ob_buf_append_varint(&b, bad_tag));
        CHECK(ob_buf_append_varint(&b, 1u));
        ob_decode_state_init(&st);
        CHECK(ob_validate_message(b.data, b.len, 0u, &st) == OB_ERR_INVALID_TAG);
        ob_buf_free(&b);
    }
}

static void test_opaque_find_two_and_remove(void) {
    ob_buf_t pkt;
    ob_buf_init(&pkt);
    CHECK(ob_buf_append_tag(&pkt, 1u, OB_WIRE_UINT));
    CHECK(ob_buf_append_varint(&pkt, 10u));
    CHECK(ob_buf_append_tag(&pkt, 2u, OB_WIRE_STRING));
    CHECK(ob_buf_append_string_payload(&pkt, "first", 5u));
    CHECK(ob_buf_append_tag(&pkt, 2u, OB_WIRE_STRING));
    CHECK(ob_buf_append_string_payload(&pkt, "second", 6u));

    ob_opaque_field_t fa, fb;
    bool found_a = false, found_b = false, dup_b = false;
    CHECK(ob_opaque_find_two(pkt.data, pkt.len, 1u, &fa, &found_a, 2u, &fb, &found_b, &dup_b));
    CHECK(found_a && fa.wire_type == OB_WIRE_UINT);
    CHECK(found_b && fb.wire_type == OB_WIRE_STRING && dup_b);

    /* Missing field and wrong wire type return false */
    uint64_t u64 = 0;
    const uint8_t *sp = NULL;
    size_t sl = 0;
    CHECK(!ob_opaque_get_u64(pkt.data, pkt.len, 99u, &u64));
    CHECK(!ob_opaque_get_u64(pkt.data, pkt.len, 2u, &u64));
    CHECK(!ob_opaque_get_string(pkt.data, pkt.len, 1u, &sp, &sl));
    CHECK(!ob_opaque_get_submsg(pkt.data, pkt.len, 1u, &sp, &sl));

    /* Splice with empty replacement removes all occurrences of field 2 */
    ob_buf_t removed;
    ob_buf_init(&removed);
    CHECK(ob_opaque_splice(pkt.data, pkt.len, 2u, NULL, 0u, &removed) == OB_OK);
    CHECK(!ob_opaque_get_string(removed.data, removed.len, 2u, &sp, &sl));
    CHECK(ob_opaque_get_u64(removed.data, removed.len, 1u, &u64) && u64 == 10u);

    /* Splice non-existent field 3 appends it */
    ob_buf_t f3;
    ob_buf_init(&f3);
    CHECK(ob_buf_append_tag(&f3, 3u, OB_WIRE_UINT));
    CHECK(ob_buf_append_varint(&f3, 333u));
    ob_buf_t appended;
    ob_buf_init(&appended);
    CHECK(ob_opaque_splice(removed.data, removed.len, 3u, f3.data, f3.len, &appended) == OB_OK);
    CHECK(ob_opaque_get_u64(appended.data, appended.len, 3u, &u64) && u64 == 333u);

    ob_buf_free(&appended);
    ob_buf_free(&f3);
    ob_buf_free(&removed);
    ob_buf_free(&pkt);
}

static void test_blind_json_edge_cases(void) {
    ob_buf_t wire;
    ob_buf_init(&wire);
    ob_buf_t js;
    ob_buf_init(&js);

    /* Empty message decodes to "{}" */
    CHECK(ob_blind_decode_json(NULL, 0u, &js) == OB_OK);
    CHECK(ob_buf_push(&js, '\0'));
    CHECK(strcmp((const char *)js.data, "{}") == 0);

    /* Non-finite floats (NaN / Inf) must return OB_ERR_NON_FINITE_FLOAT */
    CHECK(ob_buf_append_tag(&wire, 1u, OB_WIRE_FLOAT32));
    CHECK(ob_buf_append_f32_le(&wire, NAN));
    ob_buf_reset(&js);
    CHECK(ob_blind_decode_json(wire.data, wire.len, &js) == OB_ERR_NON_FINITE_FLOAT);

    ob_buf_reset(&wire);
    CHECK(ob_buf_append_tag(&wire, 1u, OB_WIRE_FLOAT64));
    CHECK(ob_buf_append_f64_le(&wire, INFINITY));
    ob_buf_reset(&js);
    CHECK(ob_blind_decode_json(wire.data, wire.len, &js) == OB_ERR_NON_FINITE_FLOAT);

    /* Invalid JSON syntax and non-object root */
    ob_buf_reset(&wire);
    CHECK(ob_blind_encode_json("{bad", 4u, false, &wire) == OB_ERR_JSON_SYNTAX);
    ob_buf_reset(&wire);
    CHECK(ob_blind_encode_json("[1,2,3]", 7u, false, &wire) == OB_ERR_JSON_SYNTAX);

    /* Empty JSON object round-trip */
    ob_buf_reset(&wire);
    CHECK(ob_blind_encode_json("{}", 2u, false, &wire) == OB_OK);
    CHECK(wire.len == 0u);

    /* Escaped strings round-trip */
    const char *esc = "{\"s\":\"a\\nb\\\"c\\\\d\"}";
    ob_buf_reset(&wire);
    CHECK(ob_blind_encode_json(esc, strlen(esc), true, &wire) == OB_OK);
    ob_buf_reset(&js);
    CHECK(ob_blind_decode_json(wire.data, wire.len, &js) == OB_OK);
    CHECK(ob_buf_push(&js, '\0'));
    CHECK(strcmp((const char *)js.data, esc) == 0);

    ob_buf_free(&js);
    ob_buf_free(&wire);
}

static void test_struct_roundtrips(void) {
    /* 1. TestAllTypes round-trip (non-self-describing and self-describing) */
    ob_test_all_types_t src;
    memset(&src, 0, sizeof(src));
    src.f1_uint32 = 42u;
    src.f2_uint64 = 9876543210ULL;
    src.f3_sint32 = -123;
    src.f4_sint64 = -9876543210LL;
    src.f5_bool = true;
    src.f6_string.data = "hello";
    src.f6_string.len = 5u;
    uint8_t raw_bytes[3] = {0xDEu, 0xADu, 0xBEu};
    src.f7_bytes.data = raw_bytes;
    src.f7_bytes.len = 3u;
    src.has_f8_sub_msg = true;
    src.f8_sub_msg.id = 7u;
    src.f8_sub_msg.label.data = "sub";
    src.f8_sub_msg.label.len = 3u;
    src.f8_sub_msg.flag = true;
    src.f8_sub_msg.score = -55;
    ob_str_t sarr[2] = {{"x", 1u}, {"yy", 2u}};
    src.f9_string_arr = sarr;
    src.f9_string_arr_len = 2u;
    uint32_t uarr[3] = {1u, 200u, 30000u};
    src.f10_uint32_arr = uarr;
    src.f10_uint32_arr_len = 3u;
    ob_all_types_submsg_t smarr[1] = {{9u, {"item", 4u}, false, 100}};
    src.f11_sub_msg_arr = smarr;
    src.f11_sub_msg_arr_len = 1u;
    ob_map_str_u64_entry_t mentries[2] = {{{"a", 1u}, 10u}, {{"b", 1u}, 20u}};
    src.f12_map_str_uint.items = mentries;
    src.f12_map_str_uint.len = 2u;
    src.f12_map_str_uint.cap = 2u;
    src.f13_float32 = 1.5f;
    src.f14_float64 = -2.25;
    src.f15_fixed32 = 0xCAFEBABEu;
    src.f16_fixed64 = 0x0123456789ABCDEFULL;
    src.f20_overflow_str.data = "overflow";
    src.f20_overflow_str.len = 8u;

    for (int sd = 0; sd < 2; sd++) {
        ob_buf_t wire;
        ob_buf_init(&wire);
        CHECK(ob_test_all_types_encode(&src, sd != 0, &wire) == OB_OK);
        ob_test_all_types_t dec;
        CHECK(ob_test_all_types_decode(wire.data, wire.len, &dec) == OB_OK);
        CHECK(dec.f1_uint32 == 42u && dec.f2_uint64 == 9876543210ULL);
        CHECK(dec.f3_sint32 == -123 && dec.f4_sint64 == -9876543210LL && dec.f5_bool);
        CHECK(dec.f6_string.len == 5u && memcmp(dec.f6_string.data, "hello", 5u) == 0);
        CHECK(dec.f7_bytes.len == 3u && memcmp(dec.f7_bytes.data, raw_bytes, 3u) == 0);
        CHECK(dec.has_f8_sub_msg && dec.f8_sub_msg.id == 7u && dec.f8_sub_msg.score == -55);
        CHECK(dec.f9_string_arr_len == 2u && dec.f10_uint32_arr_len == 3u &&
              dec.f10_uint32_arr[2] == 30000u);
        CHECK(dec.f11_sub_msg_arr_len == 1u && dec.f11_sub_msg_arr[0].id == 9u);
        CHECK(dec.f12_map_str_uint.len == 2u);
        CHECK(dec.f13_float32 == 1.5f && dec.f14_float64 == -2.25);
        CHECK(dec.f15_fixed32 == 0xCAFEBABEu && dec.f16_fixed64 == 0x0123456789ABCDEFULL);
        CHECK(dec.f20_overflow_str.len == 8u &&
              memcmp(dec.f20_overflow_str.data, "overflow", 8u) == 0);
        ob_test_all_types_free(&dec);
        ob_buf_free(&wire);
    }

    /* 2. NestedCluster round-trip */
    uint32_t ips[2] = {0x0A000001u, 0x0A000002u};
    ob_nested_nic_t nic = {1u, {"aa:bb:cc:dd:ee:ff", 17u}, ips, 2u};
    ob_nested_server_t srv = {100u, {"srv-01", 6u}, &nic, 1u};
    ob_nested_rack_t rack = {5u, {"us-east-1a", 10u}, &srv, 1u};
    ob_nested_cluster_t nc = {{"prod-east", 9u}, &rack, 1u, 999ULL};

    ob_buf_t nc_wire;
    ob_buf_init(&nc_wire);
    CHECK(ob_nested_cluster_encode(&nc, true, &nc_wire) == OB_OK);
    ob_nested_cluster_t nc_dec;
    CHECK(ob_nested_cluster_decode(nc_wire.data, nc_wire.len, &nc_dec) == OB_OK);
    CHECK(nc_dec.epoch == 999ULL && nc_dec.cluster_name.len == 9u);
    CHECK(nc_dec.racks_len == 1u && nc_dec.racks[0].rack_id == 5u);
    CHECK(nc_dec.racks[0].servers_len == 1u && nc_dec.racks[0].servers[0].server_id == 100u);
    CHECK(nc_dec.racks[0].servers[0].nics_len == 1u &&
          nc_dec.racks[0].servers[0].nics[0].ips_len == 2u &&
          nc_dec.racks[0].servers[0].nics[0].ips[1] == 0x0A000002u);
    ob_nested_cluster_free(&nc_dec);
    ob_buf_free(&nc_wire);

    /* 3. Direct ob_location_encode + ob_arena_reset */
    ob_location_t loc;
    memset(&loc, 0, sizeof(loc));
    loc.region.data = "ap-east-1";
    loc.region.len = 9u;
    loc.rack = 12u;
    ob_buf_t loc_wire;
    ob_buf_init(&loc_wire);
    CHECK(ob_location_encode(&loc, &loc_wire) == OB_OK);
    ob_decode_state_t st;
    ob_decode_state_init(&st);
    CHECK(ob_validate_message(loc_wire.data, loc_wire.len, 0u, &st) == OB_OK);
    ob_buf_free(&loc_wire);

    uint8_t stack[32];
    ob_arena_t a;
    ob_arena_init(&a, stack, sizeof(stack));
    CHECK(ob_arena_alloc(&a, 16u, 8u) != NULL);
    CHECK(ob_arena_alloc(&a, 64u, 8u) != NULL);
    CHECK(a.overflow_len == 1u);
    ob_arena_reset(&a);
    CHECK(a.pos == 0u && a.overflow_len == 0u && a.overflow_bytes == 0u);
    ob_arena_free(&a);
}

static void test_gamemaker_ffi_error_paths(void) {
    char small[2];
    char out[64];

    /* validate: empty buffer is valid, invalid args return 0.0 */
    CHECK(omnibuf_gm_validate(NULL, 0.0) == 1.0);
    CHECK(omnibuf_gm_validate(NULL, 4.0) == 0.0);
    CHECK(omnibuf_gm_validate(small, -1.0) == 0.0);
    CHECK(omnibuf_gm_validate(small, NAN) == 0.0);

    /* decode_blind_json: invalid args and bad wire return "" with error set */
    CHECK(omnibuf_gm_decode_blind_json(NULL, 4.0)[0] == '\0');
    CHECK(omnibuf_gm_last_error()[0] != '\0');
    const char bad[1] = {0x08};
    CHECK(omnibuf_gm_decode_blind_json(bad, 1.0)[0] == '\0');
    CHECK(omnibuf_gm_last_error()[0] != '\0');

    /* decode_blind_json_into: buffer too small returns -needed, bad wire returns -1.0 */
    CHECK(omnibuf_gm_decode_blind_json_into(NULL, 0.0, small, 1.0) == -2.0);
    CHECK(omnibuf_gm_decode_blind_json_into(bad, 1.0, out, sizeof(out)) == -1.0);

    /* encode_blind_json: NULL or syntax error returns -1.0 */
    CHECK(omnibuf_gm_encode_blind_json(NULL, out, sizeof(out), 0.0) == -1.0);
    CHECK(omnibuf_gm_encode_blind_json("{bad", out, sizeof(out), 0.0) == -1.0);

    /* opaque helpers: missing field and invalid field_num */
    CHECK(omnibuf_gm_opaque_has_field(NULL, 0.0, 1.0) == 0.0);
    CHECK(omnibuf_gm_opaque_has_field(NULL, 0.0, 0.0) == 0.0);
    CHECK(omnibuf_gm_opaque_field_offset(NULL, 0.0, 1.0) == -1.0);
    CHECK(omnibuf_gm_opaque_field_offset(NULL, 0.0, 0.0) == -1.0);
    CHECK(omnibuf_gm_opaque_field_wire_type(NULL, 0.0, 1.0) == -1.0);
    CHECK(omnibuf_gm_opaque_field_wire_type(NULL, 0.0, -5.0) == -1.0);

    /* opaque_splice: buffer too small, invalid field_num, and field removal */
    const char f1[2] = {0x21, 0x03}; /* field 1 uint = 1 */
    CHECK(omnibuf_gm_opaque_splice(f1, 2.0, 0.0, NULL, 0.0, out, sizeof(out)) == -1.0);
    CHECK(omnibuf_gm_opaque_splice(f1, 2.0, 1.0, f1, 2.0, small, 1.0) == -2.0);
    CHECK(omnibuf_gm_opaque_splice(f1, 2.0, 1.0, NULL, 0.0, out, sizeof(out)) == 0.0);

    /* varint_encode / decode error paths */
    CHECK(omnibuf_gm_varint_encode(16384.0, small, 2.0) == -4.0);
    CHECK(omnibuf_gm_varint_encode(16384.0, NULL, 16.0) == -4.0);
    CHECK(omnibuf_gm_varint_decode(bad, 1.0) == -1.0);
    CHECK(omnibuf_gm_varint_decode(NULL, 1.0) == -1.0);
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
    test_blind_json_mixed_arrays();
    test_split_arrays_and_arena_limits();
    test_struct_limits_and_element_caps();
    test_opaque_splice_submsg_hardening();
    test_ffi_varint_float_bounds();
    test_tree_node_depth_32_boundary();
    test_status_and_wire_primitives();
    test_malformed_wire_validation();
    test_opaque_find_two_and_remove();
    test_blind_json_edge_cases();
    test_struct_roundtrips();
    test_gamemaker_ffi_error_paths();

    printf("test_omnibuf_gm: %d assertions passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
