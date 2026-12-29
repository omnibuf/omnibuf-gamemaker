#!/usr/bin/env python3
"""Static linter for OmniBuf GML scripts, GameMaker .yy/.yyp descriptors, and C99 parity."""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GM_DIR = ROOT / "gamemaker"
HEADER_PATH = ROOT / "native" / "include" / "omnibuf_gm.h"
WIRE_GML_PATH = GM_DIR / "scripts" / "scr_omnibuf_wire" / "scr_omnibuf_wire.gml"
EXT_YY_PATH = GM_DIR / "extensions" / "ext_omnibuf_native" / "ext_omnibuf_native.yy"
YYP_PATH = GM_DIR / "omnibuf_gamemaker.yyp"

# Standard GM 2024.x+ built-in functions allowed in our GML scripts
GM_BUILTINS = {
    "array_length",
    "array_push",
    "array_sort",
    "buffer_base64_encode",
    "buffer_copy",
    "buffer_create",
    "buffer_delete",
    "buffer_exists",
    "buffer_get_address",
    "buffer_get_size",
    "buffer_peek",
    "buffer_poke",
    "buffer_read",
    "buffer_resize",
    "buffer_seek",
    "buffer_tell",
    "buffer_write",
    "frac",
    "get_timer",
    "int64",
    "is_array",
    "is_bool",
    "is_int32",
    "is_int64",
    "is_real",
    "is_string",
    "is_struct",
    "is_undefined",
    "json_parse",
    "json_stringify",
    "max",
    "min",
    "real",
    "show_debug_message",
    "string",
    "string_byte_at",
    "string_byte_length",
    "struct_exists",
    "struct_get",
    "struct_get_names",
    "struct_set",
}

GML_KEYWORDS = {
    "break",
    "case",
    "catch",
    "constructor",
    "continue",
    "default",
    "delete",
    "div",
    "do",
    "else",
    "enum",
    "exit",
    "false",
    "for",
    "function",
    "globalvar",
    "if",
    "mod",
    "new",
    "not",
    "or",
    "and",
    "repeat",
    "return",
    "static",
    "switch",
    "throw",
    "true",
    "try",
    "undefined",
    "until",
    "var",
    "while",
    "with",
}

WIRE_PARITY_MAP = {
    "OB_MAX_NESTING_DEPTH": "OMNIBUF_MAX_NESTING_DEPTH",
    "OB_MAX_FIELD_NUM": "OMNIBUF_MAX_FIELD_NUM",
    "OB_FIELD0_TAG_BYTE": "OMNIBUF_FIELD0_TAG_BYTE",
    "OB_WIRE_UINT": "OMNIBUF_WIRE_UINT",
    "OB_WIRE_SINT": "OMNIBUF_WIRE_SINT",
    "OB_WIRE_BOOL_FALSE": "OMNIBUF_WIRE_BOOL_FALSE",
    "OB_WIRE_BOOL_TRUE": "OMNIBUF_WIRE_BOOL_TRUE",
    "OB_WIRE_FIXED32": "OMNIBUF_WIRE_FIXED32",
    "OB_WIRE_FIXED64": "OMNIBUF_WIRE_FIXED64",
    "OB_WIRE_SFIXED32": "OMNIBUF_WIRE_SFIXED32",
    "OB_WIRE_SFIXED64": "OMNIBUF_WIRE_SFIXED64",
    "OB_WIRE_FLOAT32": "OMNIBUF_WIRE_FLOAT32",
    "OB_WIRE_FLOAT64": "OMNIBUF_WIRE_FLOAT64",
    "OB_WIRE_STRING": "OMNIBUF_WIRE_STRING",
    "OB_WIRE_BYTES": "OMNIBUF_WIRE_BYTES",
    "OB_WIRE_SUBMSG": "OMNIBUF_WIRE_SUBMSG",
    "OB_WIRE_ARRAY": "OMNIBUF_WIRE_ARRAY",
    "OB_WIRE_MAP": "OMNIBUF_WIRE_MAP",
    "OB_WIRE_EXTENDED": "OMNIBUF_WIRE_EXTENDED",
}


def strip_comments_and_strings(src: str, path: Path, errors: list[str]) -> str:
    """Validate string/comment termination and return code with literals blanked."""
    out: list[str] = []
    i = 0
    n = len(src)
    line = 1
    while i < n:
        ch = src[i]
        if ch == "\n":
            line += 1
            out.append("\n")
            i += 1
        elif ch == "/" and i + 1 < n and src[i + 1] == "/":
            while i < n and src[i] != "\n":
                i += 1
        elif ch == "/" and i + 1 < n and src[i + 1] == "*":
            start_line = line
            i += 2
            closed = False
            while i + 1 < n:
                if src[i] == "\n":
                    line += 1
                    out.append("\n")
                if src[i] == "*" and src[i + 1] == "/":
                    i += 2
                    closed = True
                    break
                i += 1
            if not closed:
                errors.append(f"{path}:{start_line}: unterminated block comment")
                break
        elif ch == '"':
            start_line = line
            i += 1
            out.append(" ")
            closed = False
            while i < n:
                if src[i] == "\\":
                    i += 2
                    continue
                if src[i] == '"':
                    i += 1
                    closed = True
                    break
                if src[i] == "\n":
                    errors.append(f"{path}:{start_line}: unterminated string literal")
                    break
                i += 1
            if not closed:
                errors.append(f"{path}:{start_line}: unterminated string literal")
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def check_delimiters(clean: str, path: Path, errors: list[str]) -> None:
    pairs = {"(": ")", "[": "]", "{": "}"}
    closing = {")": "(", "]": "[", "}": "{"}
    stack: list[tuple[str, int]] = []
    line = 1
    for ch in clean:
        if ch == "\n":
            line += 1
        elif ch in pairs:
            stack.append((ch, line))
        elif ch in closing:
            if not stack or stack[-1][0] != closing[ch]:
                errors.append(f"{path}:{line}: unmatched '{ch}'")
                return
            stack.pop()
    for opener, open_line in stack:
        errors.append(f"{path}:{open_line}: unclosed '{opener}'")


def check_gml_files(errors: list[str]) -> int:
    gml_files = sorted(GM_DIR.rglob("*.gml"))
    if not gml_files:
        errors.append("No .gml files found under gamemaker/")
        return 0

    declared_funcs: set[str] = set()
    cleaned_sources: dict[Path, str] = {}

    for gml in gml_files:
        src = gml.read_text(encoding="utf-8")
        clean = strip_comments_and_strings(src, gml, errors)
        check_delimiters(clean, gml, errors)
        cleaned_sources[gml] = clean

        for m in re.finditer(r"\bfunction\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(", clean):
            declared_funcs.add(m.group(1))
        for m in re.finditer(r"\bstatic\s+([A-Za-z_][A-Za-z0-9_]*)\s*=\s*function\b", clean):
            declared_funcs.add(m.group(1))

    # Load native FFI function names from ext_omnibuf_native.yy
    native_funcs: set[str] = set()
    if EXT_YY_PATH.is_file():
        ext_data = json.loads(EXT_YY_PATH.read_text(encoding="utf-8"))
        for fentry in ext_data.get("files", []):
            for fn in fentry.get("functions", []):
                native_funcs.add(fn["name"])

    allowed_calls = GM_BUILTINS | declared_funcs | native_funcs

    # Check bare function calls (ignoring method calls after '.')
    call_re = re.compile(r"(?<![.\w])([A-Za-z_][A-Za-z0-9_]*)\s*\(")
    for gml, clean in cleaned_sources.items():
        for lineno, line_text in enumerate(clean.splitlines(), start=1):
            if line_text.lstrip().startswith("#macro"):
                continue
            for m in call_re.finditer(line_text):
                ident = m.group(1)
                if ident in GML_KEYWORDS or ident in allowed_calls:
                    continue
                errors.append(f"{gml}:{lineno}: unknown function call '{ident}()'")

    return len(gml_files)


def check_yy_and_yyp(errors: list[str]) -> int:
    checked = 0
    if not YYP_PATH.is_file():
        errors.append(f"Missing .yyp manifest: {YYP_PATH}")
        return 0

    yyp = json.loads(YYP_PATH.read_text(encoding="utf-8"))
    checked += 1
    if yyp.get("resourceType") != "GMProject" or yyp.get("resourceVersion") != "2.0":
        errors.append(f"{YYP_PATH}: expected resourceType=GMProject and resourceVersion=2.0")

    resources = yyp.get("resources", [])
    if not resources:
        errors.append(f"{YYP_PATH}: resources list is empty")

    for res in resources:
        rid = res.get("id", {})
        rname = rid.get("name")
        rpath = rid.get("path")
        full = GM_DIR / rpath
        if not full.is_file():
            errors.append(f"{YYP_PATH}: referenced resource does not exist: {rpath}")
            continue
        yy = json.loads(full.read_text(encoding="utf-8"))
        checked += 1
        if yy.get("name") != rname:
            errors.append(f"{full}: name '{yy.get('name')}' does not match .yyp '{rname}'")
        if yy.get("resourceVersion") != "2.0":
            errors.append(f"{full}: expected resourceVersion=2.0")
        rtype = yy.get("resourceType")
        if rtype == "GMScript":
            companion = full.with_suffix(".gml")
            if not companion.is_file():
                errors.append(f"{full}: missing companion GML script {companion.name}")
        elif rtype == "GMExtension":
            for fentry in yy.get("files", []):
                fname = fentry.get("filename", "")
                if fname.endswith(".gml"):
                    companion = full.parent / fname
                    if not companion.is_file():
                        errors.append(f"{full}: missing extension GML file {fname}")
        else:
            errors.append(f"{full}: unexpected resourceType '{rtype}'")

    return checked


def check_wire_and_ffi_parity(errors: list[str]) -> int:
    hdr_text = HEADER_PATH.read_text(encoding="utf-8")
    gml_text = WIRE_GML_PATH.read_text(encoding="utf-8")

    c_defs: dict[str, int] = {}
    for m in re.finditer(r"#define\s+(OB_[A-Z0-9_]+)\s+(0x[0-9A-Fa-f]+|\d+)u?\b", hdr_text):
        c_defs[m.group(1)] = int(m.group(2), 0)

    gml_defs: dict[str, int] = {}
    for m in re.finditer(r"#macro\s+(OMNIBUF_[A-Z0-9_]+)\s+(0x[0-9A-Fa-f]+|\d+)\b", gml_text):
        gml_defs[m.group(1)] = int(m.group(2), 0)

    verified = 0
    for c_name, gml_name in WIRE_PARITY_MAP.items():
        if c_name not in c_defs:
            errors.append(f"{HEADER_PATH}: missing macro {c_name}")
            continue
        if gml_name not in gml_defs:
            errors.append(f"{WIRE_GML_PATH}: missing #macro {gml_name}")
            continue
        if c_defs[c_name] != gml_defs[gml_name]:
            errors.append(
                f"Wire constant mismatch: {c_name}={c_defs[c_name]} vs {gml_name}={gml_defs[gml_name]}"
            )
            continue
        verified += 1

    # Verify every exported FFI symbol in ext_omnibuf_native.yy exists in omnibuf_gm.h
    ext_data = json.loads(EXT_YY_PATH.read_text(encoding="utf-8"))
    exported_c = set(re.findall(r"OMNIBUF_GM_EXPORT\s+[^;]*?\b(omnibuf_gm_[a-z0-9_]+)\s*\(", hdr_text))
    for fentry in ext_data.get("files", []):
        for fn in fentry.get("functions", []):
            ext_name = fn.get("externalName")
            if ext_name not in exported_c:
                errors.append(f"{EXT_YY_PATH}: externalName '{ext_name}' not exported in omnibuf_gm.h")
            else:
                verified += 1

    return verified


def check_prose_rules(errors: list[str]) -> None:
    banned_patterns = (
        ("\u2014", "Unicode em-dash (U+2014)"),
        ("&mdash;", "HTML em-dash entity"),
        ("we're still paying for", "banned phrase"),
        ("still paying for", "banned phrase"),
    )
    skip_dirs = {".git", "build", "build-san", "dist", "__pycache__", "third_party"}
    for path in sorted(ROOT.rglob("*")):
        if not path.is_file():
            continue
        if any(part in skip_dirs for part in path.parts):
            continue
        if path == Path(__file__).resolve():
            continue
        if path.suffix in {".yymps", ".dylib", ".so", ".dll", ".o", ".a", ".pyc"}:
            continue
        try:
            text = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
        lower = text.lower()
        for needle, label in banned_patterns:
            if needle in text or (needle.isascii() and needle in lower):
                errors.append(f"{path.relative_to(ROOT)}: contains forbidden {label}")


def main() -> int:
    errors: list[str] = []
    gml_count = check_gml_files(errors)
    yy_count = check_yy_and_yyp(errors)
    parity_count = check_wire_and_ffi_parity(errors)
    check_prose_rules(errors)

    if errors:
        for err in errors:
            print(f"ERROR: {err}", file=sys.stderr)
        print(f"GML lint failed with {len(errors)} error(s).", file=sys.stderr)
        return 1

    print(
        f"GML lint passed: {gml_count} GML scripts, {yy_count} .yy/.yyp descriptors, "
        f"{parity_count} wire/FFI parity checks verified."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
