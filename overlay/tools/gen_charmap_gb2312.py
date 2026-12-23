#!/usr/bin/env python3
"""Rebuild the port's extended (GB2312) charmap from the upstream charmap.

The PC/ESP32 preproc consumes pc_build/charmap.txt.  The upstream repository's
charmap.txt (60,174 bytes) only contains the original single-byte GBA table
plus the generated 2-byte Chinese page codes.  The port's charmap is the same
base table with a different Chinese scheme:

    '<hanzi>' = 80 <GB2312 lead> <GB2312 trail>

0x80 is the "Chinese mode" prefix.  Control-code constants whose first byte
would otherwise be parsed in the extended range get the same 0x80 prefix
(A_BUTTON becomes 80 F8 00, etc.), and the upstream generated Chinese block
is replaced by the full GB2312 set.

This tool reconstructs that file from the upstream charmap alone.  It encodes
two facts that are not present in the upstream file:

  * the single-byte em dash mapping '—' = AE, and
  * EMOJI_UNION keeps F9 D6 (kept unprefixed in the port file).

Everything else is deterministic.  Python's built-in gb2312 codec is used to
enumerate the 7,445 GB2312 characters in code order, so no external table or
font image is needed.

Usage:
    python tools/gen_charmap_gb2312.py --upstream-charmap charmap.txt \
        --out pc_build/charmap.txt
"""

import argparse
import pathlib

MARKER = "@ === generated chinese glyphs ==="
UNPREFIXED_CONSTANTS = {"EMOJI_UNION"}
NORMALIZE_CONSTANTS = {
    "PLAYER", "STR_VAR_1", "STR_VAR_2", "STR_VAR_3", "KUN", "RIVAL",
    "AQUA", "MAGMA", "ARCHIE", "MAXIE", "KYOGRE", "GROUDON",
}


def parse_key_value(line):
    """Return (key, value) for a charmap line, or None for comments/blank."""
    body = line.split("@", 1)[0].strip()
    if "=" not in body:
        return None
    key, value = body.split("=", 1)
    return key.strip(), value.strip()


def is_character_key(key):
    return len(key) >= 3 and key.startswith("'") and key.endswith("'")


def is_escape_key(key):
    return is_character_key(key) and key[1:-1].startswith("\\") and len(key) > 3


def char_key(key):
    return key[1:-1]


def transform_base(upstream_lines):
    """Turn the upstream base table (before MARKER) into the port's base table."""
    out = []
    seen_em_dash = False
    for line in upstream_lines:
        kv = parse_key_value(line)
        if kv is None:
            out.append(line)
            continue
        key, value = kv
        if is_character_key(key):
            out.append(line)
            # The port's table reuses the '-' single-byte slot for the em dash.
            if key == "'-'" and value == "AE" and not seen_em_dash:
                out.append("'—'         = AE")
                seen_em_dash = True
            continue

        # A constant.  Normalize a handful of placeholder constants exactly as
        # the port's table does.
        if key in NORMALIZE_CONSTANTS:
            out.append(f"{key} = {value}")
            continue

        try:
            tokens = value.split()
            first = int(tokens[0], 16)
        except (ValueError, IndexError):
            out.append(line)
            continue

        # 2+ byte control codes in 0x81..0xFE get the Chinese-mode prefix.
        # FC/FD are the extended control-code and placeholder prefixes and are
        # left alone; FF is the string terminator.
        if (
            key not in UNPREFIXED_CONSTANTS
            and len(tokens) >= 2
            and 0x81 <= first <= 0xFE
            and first not in (0xFC, 0xFD)
        ):
            out.append(line.replace(f"= {value}", f"= 80 {value}", 1))
        else:
            out.append(line)
    if not seen_em_dash:
        raise SystemExit("upstream charmap: '-' = AE entry not found")
    return out


def base_chars(lines):
    chars = set()
    for line in lines:
        kv = parse_key_value(line)
        if kv is None:
            continue
        key, _ = kv
        if is_character_key(key) and not is_escape_key(key):
            chars.add(char_key(key))
    return chars


def gb2312_chars():
    """Yield (char, lead, trail) in GB2312 code order."""
    for lead in range(0xA1, 0xF8):
        for trail in range(0xA1, 0xFF):
            try:
                text = bytes([lead, trail]).decode("gb2312")
            except UnicodeDecodeError:
                continue
            if len(text) != 1:
                raise SystemExit(f"unexpected GB2312 mapping {lead:02X}{trail:02X}")
            yield text, lead, trail


def build(upstream_charmap, out):
    lines = pathlib.Path(upstream_charmap).read_text(encoding="utf-8").splitlines()
    try:
        marker = lines.index(MARKER)
    except ValueError:
        raise SystemExit(f"{upstream_charmap}: marker {MARKER!r} not found")
    upstream_base = lines[:marker]
    base = transform_base(upstream_base)

    chars = base_chars(base)
    block = []
    hanzi = punctuation = skipped = 0
    for text, lead, trail in gb2312_chars():
        if text in chars:
            skipped += 1
            continue
        if "\u4e00" <= text <= "\u9fff":
            hanzi += 1
        else:
            punctuation += 1
        # GB2312 characters are never a lone quote or backslash; single quote
        # and backslash are single-byte charmap entries already.
        if text in ("'", "\\"):
            raise SystemExit(f"refusing to emit ambiguous char {text!r}")
        block.append(f"'{text}' = 80 {lead:02X} {trail:02X}")

    result = base + [
        "@ Chinese (GB2312) character mappings",
        "@ Auto-generated - do not edit manually",
        f"@ {hanzi} hanzi + {punctuation} punctuation/symbols = {hanzi + punctuation} total ({skipped} conflicts skipped)",
        "@ CHN control code (FC 19) switches to Chinese rendering mode",
        "",
        *block,
        "",
        "@ Chinese mode control code",
        "CHN = FC 19",
    ]
    text = "\n".join(result) + "\n"
    with open(out, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(text)
    print(f"charmap: {len(base)} base lines, {hanzi} hanzi + {punctuation} symbols, {skipped} skipped")
    print(f"wrote {out}: {len(text.encode('utf-8'))} bytes, {len(result)} lines")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--upstream-charmap", required=True, help="upstream charmap.txt")
    ap.add_argument("--out", required=True, help="output extended charmap")
    args = ap.parse_args()
    build(args.upstream_charmap, args.out)


if __name__ == "__main__":
    main()
