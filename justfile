# List available recipes
default:
    @just --list

# Configure and build C99 Release targets (shared lib, unit tests, conformance adapter, benchmark)
build:
    cmake -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build -j

# Run C99 Release unit tests
test: build
    ctest --test-dir build --output-on-failure

# Build and run C99 unit tests under AddressSanitizer and UndefinedBehaviorSanitizer
test-sanitizers:
    cmake -B build-san -DCMAKE_BUILD_TYPE=Debug -DOMNIBUF_GM_ENABLE_SANITIZERS=ON -DOMNIBUF_GM_BUILD_BENCH=OFF
    cmake --build build-san --target omnibuf_gm omnibuf_gm_static test_omnibuf_gm conformance-gm -j
    ctest --test-dir build-san --output-on-failure

# Run cross-language conformance suite against blind and struct tiers
conformance adapter="./build/conformance-gm": build
    #!/usr/bin/env bash
    set -euo pipefail
    if [[ -n "${CONFORMANCE_RUNNER:-}" ]]; then
        RUNNER="$CONFORMANCE_RUNNER"
    elif [[ -x "../omnibuf-go/bin/conformance-runner" ]]; then
        RUNNER="../omnibuf-go/bin/conformance-runner"
    elif command -v conformance-runner >/dev/null 2>&1; then
        RUNNER="conformance-runner"
    elif command -v go >/dev/null 2>&1; then
        exec go run github.com/omnibuf/omnibuf-go/cmd/conformance-runner@v0.2.17 -tier blind,struct "{{adapter}}"
    else
        echo "conformance-runner binary not found; set CONFORMANCE_RUNNER or install conformance-runner" >&2
        exit 1
    fi
    "$RUNNER" -tier blind,struct "{{adapter}}"

# Build GameMaker .yymps local package archive
pack-yymps output="dist/omnibuf-gamemaker.yymps":
    python3 scripts/pack_yymps.py --output "{{output}}" --verify

# Run reproducible PeerUpdate benchmarks (-O3 -DNDEBUG) and write testdata/benchmarks.json
bench: build
    ./build/omnibuf_gm_bench

# Format C99 sources with clang-format
fmt:
    #!/usr/bin/env bash
    set -euo pipefail
    CF="$(command -v clang-format || xcrun --find clang-format 2>/dev/null || true)"
    if [[ -z "$CF" ]]; then
        echo "clang-format not found" >&2
        exit 1
    fi
    "$CF" -i native/include/*.h native/src/*.h native/src/*.c native/tests/*.c native/conformance/*.c native/benchmarks/*.c

# Check C99 formatting without modifying files
fmt-check:
    #!/usr/bin/env bash
    set -euo pipefail
    CF="$(command -v clang-format || xcrun --find clang-format 2>/dev/null || true)"
    if [[ -z "$CF" ]]; then
        echo "clang-format not found" >&2
        exit 1
    fi
    "$CF" --dry-run --Werror native/include/*.h native/src/*.h native/src/*.c native/tests/*.c native/conformance/*.c native/benchmarks/*.c

# Run GML linter, .yy/.yyp schema checks, wire-parity checks, Python checks, and C99 format checks
lint: fmt-check
    python3 tools/check_gml.py
    python3 -m py_compile scripts/pack_yymps.py tools/check_gml.py
    if command -v ruff >/dev/null 2>&1; then ruff check scripts/ tools/; fi

# Full continuous integration gate
ci: lint test test-sanitizers pack-yymps conformance
