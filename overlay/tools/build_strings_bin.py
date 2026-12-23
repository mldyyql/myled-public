#!/usr/bin/env python3
"""Build assets/strings.bin (ZLO1 runtime translation table) for the port.

The game looks strings up by the FNV-1a hash of the English GBA-charmed bytes
and returns the Chinese glyph bytes (2-byte runtime encoding + EOS).

Usage:
  python tools/build_strings_bin.py \
      --base assets/strings.bin \
      --extra tools/zh_strings_extra.tsv \
      --charmap tools/charmap_runtime.txt \
      --out assets/strings.bin

--base is an existing table whose entries are kept; --extra is a UTF-8 TSV of
"English<TAB>Chinese" pairs (with the literal \\n / \\p / \\l escapes and
{...} charmap constants used by the game's text sources).  New pairs are
encoded with the runtime charmap and appended (duplicate hashes are skipped).
"""
import argparse
import pathlib
import struct


def load_charmap(path):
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


def load_base(path):
    raw = pathlib.Path(path).read_bytes()
    if raw[:4] != b"ZLO1":
        raise SystemExit(f"{path}: not a ZLO1 table")
    count, data_off = struct.unpack_from("<II", raw, 4)
    if 12 + count * 12 > len(raw):
        raise SystemExit(f"{path}: truncated header")
    entries = {}
    for i in range(count):
        h, off, length = struct.unpack_from("<III", raw, 12 + i * 12)
        entries[h] = (off, length)
    return raw, count, data_off, entries


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", required=True)
    ap.add_argument("--extra", default="")
    ap.add_argument("--charmap", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    encode = make_encoder(args.charmap)
    raw, count, data_off, base_entries = load_base(args.base)

    # Keep the existing table's Chinese bytes verbatim (sorted by hash).
    table = {}
    for h, (off, length) in base_entries.items():
        table[h] = raw[off:off + length]
    print(f"base entries: {len(base_entries)} (unique hashes {len(table)})")

    added = 0
    duplicates = 0
    if args.extra:
        for line in pathlib.Path(args.extra).read_text(encoding="utf-8").splitlines():
            if not line.strip() or line.startswith("#"):
                continue
            en, zh = line.split("\t", 1)
            h = fnv1a(encode(en))
            if h in table:
                duplicates += 1
                continue
            table[h] = encode(zh) + b"\xff"
            added += 1
    print(f"added: {added}, duplicate hashes skipped: {duplicates}")

    hashes = sorted(table)
    new_count = len(hashes)
    new_data_off = 12 + new_count * 12
    blob = bytearray()
    index = []
    for h in hashes:
        data = table[h]
        index.append((h, new_data_off + len(blob), len(data)))
        blob += data

    out = bytearray()
    out += b"ZLO1"
    out += struct.pack("<II", new_count, new_data_off)
    for h, off, length in index:
        out += struct.pack("<III", h, off, length)
    out += blob
    pathlib.Path(args.out).write_bytes(out)
    print(f"wrote {args.out}: {len(out)} bytes, {new_count} entries")


if __name__ == "__main__":
    main()
