/// @description In-engine GameMaker benchmark comparing omnibuf_encode_struct / omnibuf_decode_struct vs json_stringify / json_parse.

/// @function omnibuf_bench_create_peer_update()
/// @return {Struct}
function omnibuf_bench_create_peer_update() {
    return {
        asn: 64512,
        router_id: "edge-rtr-fra01.core.backbone.net",
        active: true,
        uptime_sec: int64(1849203),
        rssi_dbm: -62,
        cpu_load: 0.42875,
        tags: ["tier1", "ebgp", "eu-central", "ixp-de-cix"],
        prefixes: [167772160, 172032000, 3232235520, 2886729728, 134744072, 134743040],
        location: {
            region: "eu-central-1",
            datacenter: "FRA-Equinix-FR5",
            city: "Frankfurt",
            rack: 42,
            latitude: 50.1109,
            longitude: 8.6821
        },
        neighbors: [
            { peer_asn: 3356, router: "ae0.fra1.level3.net", latency_us: 850, established: true },
            { peer_asn: 1299, router: "ffm-b5-link.telia.net", latency_us: 920, established: true },
            { peer_asn: 174, router: "be2040.ccr41.fra03.atlas.cogentco.com", latency_us: 1120, established: true },
            { peer_asn: 2914, router: "ae-12.r24.frnkge08.de.bb.gin.ntt.net", latency_us: 980, established: false }
        ],
        sequence: int64(9876543210)
    };
}

/// @function omnibuf_run_gml_benchmark(_iterations)
/// @param {Real} [_iterations=2000]
/// @return {Struct} Summary metrics comparing pure GML OmniBuf vs built-in JSON
function omnibuf_run_gml_benchmark(_iterations = 2000) {
    var _sample = omnibuf_bench_create_peer_update();

    /* Warmup and size measurement */
    var _ob_buf = omnibuf_encode_struct(_sample, true);
    var _ob_bytes = buffer_get_size(_ob_buf);
    var _js_str = json_stringify(_sample);
    var _js_bytes = string_byte_length(_js_str);

    /* 1. OmniBuf struct encode */
    var _t0 = get_timer();
    for (var _i = 0; _i < _iterations; _i++) {
        var _b = omnibuf_encode_struct(_sample, true);
        buffer_delete(_b);
    }
    var _ob_enc_us = (get_timer() - _t0) / _iterations;

    /* 2. JSON stringify */
    _t0 = get_timer();
    for (var _i = 0; _i < _iterations; _i++) {
        var _s = json_stringify(_sample);
    }
    var _js_enc_us = (get_timer() - _t0) / _iterations;

    /* 3. OmniBuf struct decode */
    _t0 = get_timer();
    for (var _i = 0; _i < _iterations; _i++) {
        var _d = omnibuf_decode_struct(_ob_buf, _ob_bytes);
    }
    var _ob_dec_us = (get_timer() - _t0) / _iterations;

    /* 4. JSON parse */
    _t0 = get_timer();
    for (var _i = 0; _i < _iterations; _i++) {
        var _jd = json_parse(_js_str);
    }
    var _js_dec_us = (get_timer() - _t0) / _iterations;

    /* 5. OmniBuf Opaque single-field lookup without full decode */
    _t0 = get_timer();
    for (var _i = 0; _i < _iterations; _i++) {
        var _view = new OmniBufOpaque(_ob_buf, 0, _ob_bytes);
        var _has_f1 = _view.has_field(1);
    }
    var _ob_opaque_us = (get_timer() - _t0) / _iterations;

    buffer_delete(_ob_buf);

    var _summary = {
        iterations: _iterations,
        omnibuf_wire_bytes: _ob_bytes,
        json_wire_bytes: _js_bytes,
        omnibuf_encode_us: _ob_enc_us,
        json_encode_us: _js_enc_us,
        omnibuf_decode_us: _ob_dec_us,
        json_decode_us: _js_dec_us,
        omnibuf_opaque_lookup_us: _ob_opaque_us
    };

    show_debug_message("OmniBuf GML Benchmark (" + string(_iterations) + " iters): " + json_stringify(_summary));
    return _summary;
}
