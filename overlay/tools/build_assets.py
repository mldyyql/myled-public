#!/usr/bin/env python3
import argparse, json
from pathlib import Path

def fnv1a64(data: bytes) -> int:
    h = 0xcbf29ce484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001b3) & 0xffffffffffffffff
    return h

p = argparse.ArgumentParser()
p.add_argument("--root", required=True)
p.add_argument("--manifest", required=True)
p.add_argument("--out", required=True)
a = p.parse_args()
root = Path(a.root)
entries = []
for item in json.loads(Path(a.manifest).read_text(encoding="utf-8-sig")):
    data = (root / item["file"]).read_bytes()
    key = (item["src"] + "\0" + item["ext"]).encode()
    entries.append((fnv1a64(key), data))
entries.sort(key=lambda x: x[0])
count = len(entries)
data_offset = 16 + 24 * count
blob = bytearray()
index = []
for h, data in entries:
    index.append((h, data_offset + len(blob), len(data)))
    blob += data
out = Path(a.out)
out.parent.mkdir(parents=True, exist_ok=True)
with out.open("wb") as f:
    f.write(b"PKA1")
    f.write((1).to_bytes(4, "little"))
    f.write(count.to_bytes(4, "little"))
    f.write(data_offset.to_bytes(4, "little"))
    for h, off, size in index:
        f.write(h.to_bytes(8, "little"))
        f.write(off.to_bytes(4, "little"))
        f.write(size.to_bytes(4, "little"))
        f.write((0).to_bytes(2, "little"))
        f.write((0).to_bytes(2, "little"))
        f.write((0).to_bytes(4, "little"))
    f.write(blob)
print(f"packed {count} entries, {out.stat().st_size} bytes -> {out}")
