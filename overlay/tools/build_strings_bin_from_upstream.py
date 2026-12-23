#!/usr/bin/env python3
"""Build a ZLO1 base table from the upstream src/strings_ch.c.

The upstream Chinese localization stores every translation as a pair of C
string arrays (sEnN / sZhN) plus a hash-sorted lookup table.  The ESP32 port
uses a compact ZLO1 table instead: FNV-1a hash of the English GBA bytes ->
Chinese GBA bytes + 0xFF.  This tool performs that conversion without needing
the upstream C compiler or preproc.

Usage:
    python tools/build_strings_bin_from_upstream.py \
        --upstream <upstream-repo> \
        --charmap tools/charmap_runtime.txt \
        --out build/strings_base.bin

--upstream may be the repository root or the strings_ch.c file itself.
The Chinese bytes are encoded with --charmap, the same encoder semantics as
tools/preproc (characters, \\n/\\p/\\l escapes and {CONSTANT} placeholders).
The hash stored in the C table is checked against the encoded English for every
entry; a mismatch is a hard error, so a bad parse or charmap can never produce a
silently wrong table.

After this, use the normal tool to append the port's extra translations:
    python tools/build_strings_bin.py --base build/strings_base.bin \
        --extra tools/zh_strings_extra.tsv \
        --charmap tools/charmap_runtime.txt --out assets/strings.bin
"""

import argparse
import pathlib
import re
import struct
import sys


def load_charmap(path):
    """Split charmap.txt into (characters, escapes, constants)."""
    characters, escapes, constants = {}, {}, {}
    for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        line = line.split("@")[0].strip()
        if "=" not in line:
            continue
        key, value = line.split("=", 1)
        key, value = key.strip(), value.strip()
        if not key:
            continue
        try:
            encoded = bytes(int(part, 16) for part in value.split())
        except ValueError:
            continue
        if key.startswith("'") and key.endswith("'") and len(key) >= 3:
            text = key[1:-1]
            if text.startswith("\\") and len(text) > 1:
                escaped = text[1:]
                if escaped in ("'", "\\"):
                    characters[escaped] = encoded
                else:
                    escapes[escaped] = encoded
            else:
                characters[text] = encoded
        elif key.isidentifier() or key.replace("_", "").isalnum():
            constants[key] = encoded
    return characters, escapes, constants


def make_encoder(charmap_path):
    chars, escapes, constants = load_charmap(charmap_path)
    aliases = {"'": "\u2019"}

    def enc_int(token):
        if token.startswith("0x"):
            digits = token[2:]
            size = {2: 1, 4: 2, 8: 4}.get(len(digits))
            if size is None:
                raise KeyError(token)
            return int(digits, 16).to_bytes(size, "little")
        if not token.isdigit():
            raise KeyError(token)
        value = int(token)
        return value.to_bytes(1 if value < 0x100 else 2 if value < 0x10000 else 4, "little")

    def encode(text):
        out = bytearray()
        pos = 0
        while pos < len(text):
            char = text[pos]
            if char == "\\":
                pos += 1
                if pos >= len(text):
                    raise KeyError("dangling backslash")
                escaped = text[pos]
                if escaped == '"':
                    out += chars['"']
                elif escaped == "\\":
                    out += chars["\\"]
                elif escaped in escapes:
                    out += escapes[escaped]
                else:
                    raise KeyError(f"unknown escape '\\{escaped}'")
                pos += 1
            elif char == "{":
                end = text.find("}", pos)
                if end < 0:
                    raise KeyError("unterminated '{' control code")
                for token in text[pos + 1:end].split():
                    if token[0].isdigit():
                        out += enc_int(token)
                    elif token in constants:
                        out += constants[token]
                    else:
                        raise KeyError(f"unknown constant '{token}'")
                pos = end + 1
            elif char in chars:
                out += chars[char]
                pos += 1
            elif char in aliases and aliases[char] in chars:
                out += chars[aliases[char]]
                pos += 1
            else:
                raise KeyError(f"character {char!r} is not in the charmap")
        return bytes(out)

    return encode


def fnv1a(data):
    h = 2166136261
    for byte in data:
        h = ((h ^ byte) * 16777619) & 0xFFFFFFFF
    return h


def extract_c_literal(text, start):
    """Return (literal, index after closing quote) for a C string literal.

    start points at the opening double quote.  '' escapes are left verbatim
    because they are charmap escapes (\\n, \\p, ...) rather than C escapes.
    """
    assert text[start] == '"'
    i = start + 1
    while i < len(text):
        if text[i] == "\\":
            i += 2
            continue
        if text[i] == '"':
            return text[start + 1:i], i + 1
        i += 1
    raise ValueError("unterminated string literal")


def _find_literals(source, prefix):
    """Yield (index, raw literal) for every `static const u8 s<prefix>N[] = _("...");`."""
    marker = f"static const u8 s{prefix}"
    pos = 0
    while True:
        pos = source.find(marker, pos)
        if pos < 0:
            return
        m = re.match(r"static const u8 s" + re.escape(prefix) + r"(\d+)\[\] = _\(", source[pos:pos + 80])
        if not m:
            pos += len(marker)
            continue
        quote = source.find('"', pos)
        literal, end = extract_c_literal(source, quote)
        tail = source[end:end + 3]
        if not tail.startswith(");"):
            raise ValueError(f"unexpected syntax after s{prefix}{m.group(1)} literal: {tail!r}")
        yield int(m.group(1)), literal
        pos = end


def load_upstream_strings(source_path):
    source = pathlib.Path(source_path).read_text(encoding="utf-8")
    en = dict(_find_literals(source, "En"))
    zh = dict(_find_literals(source, "Zh"))
    table = []
    for m in re.finditer(r"\{\s*0x([0-9A-Fa-f]+)\s*,\s*sEn(\d+)\s*,\s*sZh(\d+)\s*\}", source):
        table.append((int(m.group(1), 16), int(m.group(2)), int(m.group(3))))
    if not table:
        raise SystemExit(f"{source_path}: no LocalizedString table found")
    missing = [i for _, i, _ in table if i not in en or i not in zh]
    if missing:
        raise SystemExit(f"{source_path}: table references missing literals, e.g. sEn{missing[0]}")
    extra_en = sorted(set(en) - {i for _, i, _ in table})
    if extra_en:
        raise SystemExit(f"{source_path}: sEn arrays not referenced by table: {extra_en[:5]}")
    return en, zh, table


def build(upstream, charmap, out):
    p = pathlib.Path(upstream)
    source_path = p / "src" / "strings_ch.c" if p.is_dir() else p
    en, zh, table = load_upstream_strings(source_path)
    encode = make_encoder(charmap)

    entries = {}
    mismatches = []
    encoded_en_cache = {}
    for stored_hash, en_idx, zh_idx in table:
        en_text = en[en_idx]
        try:
            encoded_en = encode(en_text)
            actual = fnv1a(encoded_en)
        except KeyError as exc:
            mismatches.append((en_idx, "english encode: " + str(exc)))
            continue
        encoded_en_cache[en_idx] = encoded_en
        if actual != stored_hash:
            mismatches.append((en_idx, f"hash {actual:08X} != stored {stored_hash:08X}"))
            continue
        try:
            encoded_zh = encode(zh[zh_idx])
        except KeyError as exc:
            mismatches.append((zh_idx, "chinese encode: " + str(exc)))
            continue
        previous = entries.get(stored_hash)
        if previous is not None and previous != encoded_zh + b"\xff":
            mismatches.append((zh_idx, "duplicate English hash with different Chinese bytes"))
            continue
        entries[stored_hash] = encoded_zh + b"\xff"

    if mismatches:
        for idx, reason in mismatches[:20]:
            print(f"ERROR idx {idx}: {reason}", file=sys.stderr)
        raise SystemExit(f"{len(mismatches)} entries failed verification; refusing to write")

    hashes = sorted(entries)
    count = len(hashes)
    data_off = 12 + count * 12
    out_bytes = bytearray(b"ZLO1")
    out_bytes += struct.pack("<II", count, data_off)
    blob = bytearray()
    for h in hashes:
        data = entries[h]
        out_bytes += struct.pack("<III", h, data_off + len(blob), len(data))
        blob += data
    out_bytes += blob
    pathlib.Path(out).write_bytes(out_bytes)
    print(f"upstream entries: {len(table)}; unique hashes: {count}")
    print(f"wrote {out}: {len(out_bytes)} bytes")
    return count


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--upstream", required=True, help="upstream repo root or src/strings_ch.c")
    ap.add_argument("--charmap", required=True, help="runtime charmap (upstream charmap.txt)")
    ap.add_argument("--out", required=True, help="output ZLO1 base table")
    args = ap.parse_args()
    build(args.upstream, args.charmap, args.out)


if __name__ == "__main__":
    main()
