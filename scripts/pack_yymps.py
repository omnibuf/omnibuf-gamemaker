#!/usr/bin/env python3
"""Build and verify a GameMaker .yymps local package archive for OmniBuf."""

from __future__ import annotations

import argparse
import json
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GM_DIR = ROOT / "gamemaker"
BUILD_DIR = ROOT / "build"

DEFAULT_VERSION = "0.1.0"

NATIVE_BINARIES = (
    "libomnibuf_gm.dylib",
    "libomnibuf_gm.so",
    "libomnibuf_gm_arm64.so",
    "omnibuf_gm.dll",
)


def normalize_version(version: str) -> str:
    cleaned = version.strip()
    if cleaned.startswith("v") and len(cleaned) > 1 and cleaned[1].isdigit():
        cleaned = cleaned[1:]
    return cleaned or DEFAULT_VERSION


def build_metadata(version: str) -> dict[str, str]:
    return {
        "package_id": "com.omnibuf.gamemaker",
        "display_name": "OmniBuf for GameMaker",
        "version": normalize_version(version),
        "package_type": "asset",
        "ide_version": "2024.11.0.179",
        "spec_version": "v1 DRAFT-1",
        "license": "Apache-2.0",
    }


def collect_entries(native_dir: Path | None = None) -> tuple[list[tuple[str, Path]], list[str]]:
    yyp_path = GM_DIR / "omnibuf_gamemaker.yyp"
    if not yyp_path.is_file():
        raise FileNotFoundError(f"Missing project manifest: {yyp_path}")

    entries_by_arcname: dict[str, Path] = {}
    entries_by_arcname["omnibuf_gamemaker.yyp"] = yyp_path

    for sub in ("scripts", "extensions"):
        base = GM_DIR / sub
        if not base.is_dir():
            continue
        for file_path in sorted(base.rglob("*")):
            if file_path.is_file() and not file_path.name.startswith("."):
                arcname = file_path.relative_to(GM_DIR).as_posix()
                entries_by_arcname[arcname] = file_path

    # Search candidate native library directories (explicit --native-dir overrides build/)
    search_dirs: list[Path] = []
    if BUILD_DIR.is_dir():
        search_dirs.append(BUILD_DIR)
    if native_dir is not None:
        if not native_dir.is_dir():
            raise FileNotFoundError(f"Native directory does not exist: {native_dir}")
        search_dirs.append(native_dir)

    for sdir in search_dirs:
        for lib_name in NATIVE_BINARIES:
            candidate = sdir / lib_name
            if candidate.is_file():
                arcname = f"extensions/ext_omnibuf_native/{lib_name}"
                entries_by_arcname[arcname] = candidate

    bundled_natives = sorted(
        lib_name
        for lib_name in NATIVE_BINARIES
        if f"extensions/ext_omnibuf_native/{lib_name}" in entries_by_arcname
    )
    ordered = sorted(entries_by_arcname.items(), key=lambda item: item[0])
    return ordered, bundled_natives


def write_yymps(
    output_path: Path, version: str = DEFAULT_VERSION, native_dir: Path | None = None
) -> tuple[int, list[str]]:
    entries, bundled_natives = collect_entries(native_dir=native_dir)
    output_path.parent.mkdir(parents=True, exist_ok=True)

    meta = build_metadata(version)
    meta_bytes = (json.dumps(meta, indent=2) + "\n").encode("utf-8")
    fixed_time = (2026, 1, 1, 0, 0, 0)

    with zipfile.ZipFile(output_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        meta_info = zipfile.ZipInfo("metadata.json", date_time=fixed_time)
        meta_info.compress_type = zipfile.ZIP_DEFLATED
        zf.writestr(meta_info, meta_bytes)

        for arcname, file_path in entries:
            info = zipfile.ZipInfo(arcname, date_time=fixed_time)
            info.compress_type = zipfile.ZIP_DEFLATED
            zf.writestr(info, file_path.read_bytes())

    return len(entries) + 1, bundled_natives


def verify_yymps(output_path: Path, expected_version: str | None = None) -> None:
    if not output_path.is_file():
        raise FileNotFoundError(f"Archive not created: {output_path}")

    with zipfile.ZipFile(output_path, "r") as zf:
        bad = zf.testzip()
        if bad is not None:
            raise ValueError(f"Corrupt ZIP member: {bad}")

        names = set(zf.namelist())
        for required in (
            "metadata.json",
            "omnibuf_gamemaker.yyp",
            "scripts/scr_omnibuf_wire/scr_omnibuf_wire.gml",
            "scripts/scr_omnibuf_wire/scr_omnibuf_wire.yy",
            "extensions/ext_omnibuf_native/ext_omnibuf_native.yy",
        ):
            if required not in names:
                raise ValueError(f"Missing required .yymps entry: {required}")

        meta = json.loads(zf.read("metadata.json").decode("utf-8"))
        if meta.get("package_id") != "com.omnibuf.gamemaker":
            raise ValueError("metadata.json package_id mismatch")
        if expected_version is not None and meta.get("version") != normalize_version(
            expected_version
        ):
            raise ValueError(
                f"metadata.json version mismatch: got {meta.get('version')}, "
                f"want {normalize_version(expected_version)}"
            )

        yyp = json.loads(zf.read("omnibuf_gamemaker.yyp").decode("utf-8"))
        for res in yyp.get("resources", []):
            res_path = res["id"]["path"]
            if res_path not in names:
                raise ValueError(f"Resource referenced in .yyp missing from archive: {res_path}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Pack GameMaker .yymps local package archive")
    parser.add_argument(
        "--output",
        default=str(ROOT / "dist" / "omnibuf-gamemaker.yymps"),
        help="Destination .yymps archive path",
    )
    parser.add_argument(
        "--version",
        default=DEFAULT_VERSION,
        help="Package version string embedded into metadata.json (e.g. 0.1.0 or v0.1.0)",
    )
    parser.add_argument(
        "--native-dir",
        default=None,
        help="Optional directory containing prebuilt native extension binaries to bundle",
    )
    parser.add_argument(
        "--verify",
        action="store_true",
        help="Verify archive integrity and resource references after writing",
    )
    args = parser.parse_args()

    out_path = Path(args.output)
    if not out_path.is_absolute():
        out_path = ROOT / out_path

    native_dir: Path | None = None
    if args.native_dir is not None:
        native_dir = Path(args.native_dir)
        if not native_dir.is_absolute():
            native_dir = ROOT / native_dir

    count, bundled = write_yymps(out_path, version=args.version, native_dir=native_dir)
    if args.verify:
        verify_yymps(out_path, expected_version=args.version)
    bundled_label = ", ".join(bundled) if bundled else "none"
    print(
        f"Packed {out_path} ({count} files, {out_path.stat().st_size} bytes, "
        f"version={normalize_version(args.version)}, native=[{bundled_label}])"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
