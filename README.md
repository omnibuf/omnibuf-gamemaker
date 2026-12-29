# omnibuf-gamemaker

[![CI](https://github.com/omnibuf/omnibuf-gamemaker/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/omnibuf/omnibuf-gamemaker/actions/workflows/ci.yml?query=branch%3Amain)
[![GitHub Release](https://img.shields.io/github/v/release/omnibuf/omnibuf-gamemaker?label=release%20.yymps)](https://github.com/omnibuf/omnibuf-gamemaker/releases/latest)
[![OmniBuf Spec: v1 DRAFT-1](https://img.shields.io/badge/OmniBuf%20Spec-v1%20DRAFT--1-FF4F18)](https://omnibuf.com/spec)
[![License: Apache-2.0](https://img.shields.io/badge/License-Apache--2.0-blue.svg)](./LICENSE)
[![Website](https://img.shields.io/badge/website-omnibuf.com-111111?style=flat&labelColor=111111&color=D4FF33)](https://omnibuf.com)

Pure GML runtime, GameMaker local package (`.yymps`), and C99 native extension (`libomnibuf_gm`) for [OmniBuf Wire Specification v1 DRAFT-1](https://omnibuf.com/spec).

## Install

Build the `.yymps` local package and import it in GameMaker IDE via **Tools > Import Local Package**:

```sh
just build
just pack-yymps
```

The package bundles all pure GML scripts (`scr_omnibuf_*`) and the `ext_omnibuf_native` extension descriptor targeting macOS, Linux, and Windows.

## Quick usage (GML)

### Drop-in binary struct serialization

Replace `json_stringify` / `json_parse` with compact binary buffers that keep field names inline through `Field #0`:

```gml
var _player = {
    id: 42,
    name: "Aria",
    hp: -15,
    pos: { x: 128.5, y: 64.25 },
    tags: ["knight", "party-1"]
};

var _buf = omnibuf_encode_struct(_player, true);
var _decoded = omnibuf_decode_struct(_buf);
buffer_delete(_buf);
```

### Lazy Opaque lookup and splicing

Hop past untargeted fields without decoding the full packet:

```gml
var _view = new OmniBufOpaque(_buf);
var _loc = _view.get_submsg(9);
var _city = _loc.get_string(3);

var _enc = new OmniBufEncoder(16);
_enc.write_uint(11, _view.get_uint(11) + int64(1));
var _repl = _enc.finish_buffer();
var _updated = _view.splice_raw(11, _repl, _enc.length);
_enc.destroy();
buffer_delete(_repl);
```

### Native C99 FFI acceleration

Pass raw `buffer_get_address(_buf)` pointers directly to `ext_omnibuf_native`:

```gml
if (omnibuf_native_validate(_buf)) {
    var _res = omnibuf_native_decode_blind(_buf);
    if (_res.ok) {
        show_debug_message(_res.value);
    }
}
```

## Architecture

- **Pure GML Runtime (`gamemaker/scripts/`):** Works on every GameMaker 2024.x+ target including HTML5, consoles, and mobile without native binaries. Implements TZCNT prefix-varints, ZigZag signed ints, strict UTF-8 validation, single-pass container length backpatching, `Field #0` self-describing headers, `MaxNestingDepth = 32`, canonical booleans, `WireExtended`, blind inspection, lazy `OmniBufOpaque` views, and GML struct encoding.
- **C99 Native Extension (`native/`):** Strict ISO C99 shared library (`libomnibuf_gm`) built with CMake in Release and ASan/UBSan modes. Exposes GameMaker's `double` / `const char*` / `buffer_get_address` FFI ABI for zero-copy validation, blind JSON conversion, and `Opaque` field splicing.
- **Conformance (`native/conformance/conformance_gm.c`):** Wired to the language-independent OmniBuf `conformance-runner` across `-tier blind,struct` with 482/482 passing cases and 0 skipped.
- **Benchmarks (`native/benchmarks/bench_gm.c` & `scr_omnibuf_bench.gml`):** Reproducible `PeerUpdate` benchmark suite (`just bench`) writing structured results to `testdata/benchmarks.json`.

## Development

```sh
just fmt              # Format C99 sources with clang-format
just lint             # Run GML linter, .yy/.yyp schema checks, parity checks, and clang-format check
just test             # Build and run Release C99 unit tests
just test-sanitizers  # Build and run Debug ASan/UBSan C99 tests
just conformance      # Run conformance-runner (-tier blind,struct)
just pack-yymps       # Build and verify dist/omnibuf-gamemaker.yymps
just bench            # Run PeerUpdate benchmark suite and update testdata/benchmarks.json
just ci               # Full local CI gate
```

## License

Apache-2.0
