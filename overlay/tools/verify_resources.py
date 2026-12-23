#!/usr/bin/env python3
"""Check a generated resource tree (ZLO1, latfont, charmap, a.pak)."""
import argparse
import hashlib
import json
import pathlib
import struct
import sys


def fnv1a32(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def fnv1a64(data):
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def parse_zlo(path):
    raw = pathlib.Path(path).read_bytes()
    assert raw[:4] == b"ZLO1", "bad magic"
    count, data_off = struct.unpack_from("<II", raw, 4)
    assert data_off == 12 + count * 12, (data_off, count)
    hashes = []
    entries = []
    for i in range(count):
        h, off, length = struct.unpack_from("<III", raw, 12 + i * 12)
        assert 0 < length and off + length <= len(raw), (i, h, off, length, len(raw))
        data = raw[off:off + length]
        assert data[-1] == 0xFF, (i, h)
        hashes.append(h)
        entries.append((h, off, length))
    assert hashes == sorted(hashes), "hash index not sorted"
    assert len(set(hashes)) == count, "duplicate hashes"
    # every data byte is covered exactly once, after the index
    assert entries[0][1] == data_off
    end = data_off
    for h, off, length in entries:
        assert off == end, "gap/overlap in data"
        end += length
    assert end == len(raw), (end, len(raw))
    return count, data_off, raw, {h: raw[off:off + length] for h, off, length in entries}


def parse_pak(path):
    raw = pathlib.Path(path).read_bytes()
    assert raw[:4] == b"PKA1", "bad pak magic"
    version, count, off = struct.unpack_from("<III", raw, 4)
    assert version == 1 and off == 16 + count * 24, (version, count, off)
    entries = []
    for i in range(count):
        h, doff, length, a, b, c = struct.unpack_from("<QIIHHI", raw, 16 + i * 24)
        entries.append((h, doff, length, raw[doff:doff + length]))
    assert all(entries[i][0] <= entries[i + 1][0] for i in range(count - 1)), "pak keys not sorted"
    return count, entries


def sha256(path):
    return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--project", required=True)
    ap.add_argument("--upstream", required=True)
    ap.add_argument("--reference", required=True)
    args = ap.parse_args()
    p = pathlib.Path(args.project)
    up = pathlib.Path(args.upstream)
    ref = pathlib.Path(args.reference)

    print("== ZLO1 ==")
    count, data_off, raw, entries = parse_zlo(p / "assets" / "strings.bin")
    print(f"assets/strings.bin: count={count} data_off={data_off} bytes={len(raw)}")
    print("sha256:", sha256(p / "assets" / "strings.bin"))
    assert (p / "assets" / "strings.bin").read_bytes() == (ref / "assets" / "strings.bin").read_bytes()
    print("matches reference: yes")

    print("\n== upstream-to-ZLO conversion ==")
    # Count upstream table entries and duplicate hashes.
    src = (up / "src" / "strings_ch.c").read_text(encoding="utf-8")
    import re
    table = re.findall(r"\{\s*0x([0-9A-Fa-f]+)\s*,\s*sEn(\d+)\s*,\s*sZh(\d+)\s*\}", src)
    table_hashes = [int(m[0], 16) for m in table]
    print(f"upstream table entries={len(table_hashes)} unique hashes={len(set(table_hashes))}")
    missing = set(table_hashes) - set(entries)
    print(f"upstream hashes missing from generated final table={len(missing)}")
    assert not missing
    extra = 0
    for line in (p / "tools" / "zh_strings_extra.tsv").read_text(encoding="utf-8").splitlines():
        if line.strip() and not line.startswith("#"):
            extra += 1
    print(f"extra TSV pairs={extra}; base unique + extra = {len(set(table_hashes)) + extra}")

    print("\n== charmap ==")
    runtime = (p / "tools" / "charmap_runtime.txt").read_bytes()
    upstream_charmap = (up / "charmap.txt").read_bytes()
    assert runtime == upstream_charmap
    print(f"tools/charmap_runtime.txt == upstream charmap.txt ({len(runtime)} bytes)")
    ext = (p / "pc_build" / "charmap.txt").read_text(encoding="utf-8").splitlines()
    cjk = [l for l in ext if "'" in l and any("\u4e00" <= c <= "\u9fff" for c in l)]
    print(f"pc_build/charmap.txt lines={len(ext)} CJK entries={len(cjk)} bytes={(p/'pc_build/charmap.txt').stat().st_size}")
    assert (p / "pc_build" / "charmap.txt").read_bytes() == (ref / "pc_build" / "charmap.txt").read_bytes()
    print("matches reference: yes")

    print("\n== latfont ==")
    font = p / "pc_build" / "graphics" / "fonts" / "chinese.latfont"
    print(f"bytes={font.stat().st_size} sha256={sha256(font)}")
    assert font.read_bytes() == (ref / "pc_build" / "graphics" / "fonts" / "chinese.latfont").read_bytes()
    print("matches reference: yes")

    print("\n== a.pak ==")
    manifest = json.loads((p / "assets" / "manifest.json").read_text(encoding="utf-8-sig"))
    expected_keys = {}
    for item in manifest:
        key = (item["src"] + "\0" + item["ext"]).encode()
        expected_keys[fnv1a64(key)] = (item["file"], (p / "pc_build" / item["file"]).read_bytes())
    count, entries = parse_pak(p / "pc_build" / "assets" / "a.pak")
    assert count == len(expected_keys) and set(h for h, _, _, _ in entries) == set(expected_keys)
    print(f"pack entries={count}")
    for h, off, length, data in entries:
        rel, want = expected_keys[h]
        assert data == want, rel
        print(f"  {rel}: {length} bytes, data equals source")
    assert (p / "pc_build" / "assets" / "a.pak").read_bytes() == (ref / "pc_build" / "assets" / "a.pak").read_bytes()
    assert (p / "esp32" / "assets" / "a.pak").read_bytes() == (ref / "esp32" / "assets" / "a.pak").read_bytes()
    print("sha256:", sha256(p / "pc_build" / "assets" / "a.pak"))
    print("matches reference: yes")

    print("\n== all generated file hashes ==")
    for rel in [
        "tools/charmap_runtime.txt", "assets/strings.bin", "pc_build/charmap.txt",
        "pc_build/graphics/fonts/chinese.png", "pc_build/graphics/fonts/chinese.latfont",
        "pc_build/assets/strings.bin", "pc_build/assets/a.pak", "esp32/assets/a.pak",
    ]:
        print(f"{sha256(p / rel)}  {rel}")
    print("\nALL CHECKS PASSED")


if __name__ == "__main__":
    main()
