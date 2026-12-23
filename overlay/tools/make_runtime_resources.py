#!/usr/bin/env python3
"""Generate the runtime resources needed by the ESP32/PC port.

The port does not keep generated game data in the overlay repository.  After
applying the overlay to an upstream pokeemerald-zh checkout, run this tool once
(with that checkout as --project) to produce:

    tools/charmap_runtime.txt                    copy of upstream charmap.txt
    assets/strings.bin                           ZLO1 table (15,552 entries)
    pc_build/charmap.txt                         extended GB2312 charmap
    pc_build/graphics/fonts/chinese.png          copied from upstream
    pc_build/graphics/fonts/chinese.latfont      generated with gbagfx
    pc_build/assets/strings.bin                  input for build_assets.py
    pc_build/assets/a.pak                        PC runtime asset pack
    esp32/assets/a.pak                           embedded FAT image input

Optionally (--update-tf-card) the same a.pak is copied to
firmware/tf_card/assets/a.pak for the TF-card release.

Inputs that must already exist in --project:
    tools/build_strings_bin_from_upstream.py   (this overlay)
    tools/build_strings_bin.py                 (this overlay)
    tools/gen_charmap_gb2312.py                (this overlay)
    tools/build_assets.py                      (this overlay)
    tools/zh_strings_extra.tsv                 (this overlay)
    assets/manifest.json                       (this overlay)
    pc_build/tools/gbagfx/gbagfx.exe           (or pass --gbagfx)

Upstream inputs (not in the overlay):
    <upstream>/src/strings_ch.c
    <upstream>/charmap.txt
    <upstream>/graphics/fonts/chinese.png

Usage:
    python tools/make_runtime_resources.py --upstream C:\\src\\pokeemerald-zh --project .
    python tools/make_runtime_resources.py --upstream ..\\pokeemerald-zh --project . ^
        --reference C:\\src\\myled-reference
"""
import argparse
import pathlib
import shutil
import subprocess
import sys
import tempfile


FILES = [
    "tools/charmap_runtime.txt",
    "assets/strings.bin",
    "pc_build/charmap.txt",
    "pc_build/graphics/fonts/chinese.png",
    "pc_build/graphics/fonts/chinese.latfont",
    "pc_build/assets/strings.bin",
    "pc_build/assets/a.pak",
    "esp32/assets/a.pak",
]


def run(args, cwd=None):
    print("+ " + " ".join(str(a) for a in args), flush=True)
    subprocess.run([str(a) for a in args], check=True, cwd=cwd)


def need(path, hint=""):
    p = pathlib.Path(path)
    if not p.exists():
        raise SystemExit(f"missing required file: {p}" + (f" ({hint})" if hint else ""))
    return p


def compare(reference, project):
    print("\n=== comparison with reference ===")
    mismatches = 0
    for rel in FILES:
        a = pathlib.Path(reference) / rel
        b = pathlib.Path(project) / rel
        if not a.exists() or not b.exists():
            print(f"MISSING  {rel}  reference={a.exists()} generated={b.exists()}")
            mismatches += 1
            continue
        if a.read_bytes() == b.read_bytes():
            print(f"OK       {rel}  ({a.stat().st_size} bytes)")
        else:
            print(f"DIFF     {rel}  reference={a.stat().st_size} generated={b.stat().st_size}")
            mismatches += 1
    if mismatches:
        raise SystemExit(f"{mismatches} reference comparisons failed")
    print("all generated files are byte-identical to the reference")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--upstream", required=True, help="upstream pokeemerald-zh checkout")
    ap.add_argument("--project", required=True, help="project root (overlay applied over upstream)")
    ap.add_argument("--gbagfx", default=None, help="gbagfx executable (default: <project>/pc_build/tools/gbagfx/gbagfx.exe)")
    ap.add_argument("--reference", default=None, help="optional reference tree to byte-compare against")
    ap.add_argument("--update-tf-card", action="store_true", help="also copy a.pak to firmware/tf_card/assets")
    args = ap.parse_args()

    upstream = pathlib.Path(args.upstream).resolve()
    project = pathlib.Path(args.project).resolve()
    need(upstream / "src" / "strings_ch.c", "upstream checkout")
    need(upstream / "charmap.txt", "upstream checkout")
    need(upstream / "graphics" / "fonts" / "chinese.png", "upstream checkout")

    tools = project / "tools"
    for name in ("build_strings_bin_from_upstream.py", "build_strings_bin.py",
                 "gen_charmap_gb2312.py", "build_assets.py", "zh_strings_extra.tsv"):
        need(tools / name, "copied from this overlay")
    need(project / "assets" / "manifest.json", "copied from this overlay")

    gbagfx = pathlib.Path(args.gbagfx) if args.gbagfx else project / "pc_build" / "tools" / "gbagfx" / "gbagfx.exe"
    need(gbagfx, "or pass --gbagfx")

    # 1. Runtime charmap: identical to the upstream charmap.
    shutil.copyfile(upstream / "charmap.txt", tools / "charmap_runtime.txt")

    # 2. ZLO1 base from upstream strings_ch.c, then append the overlay's 81
    #    extra translations with the normal tool.
    (project / "assets").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="stringsgen-") as tmp:
        base = pathlib.Path(tmp) / "strings_base.bin"
        run([sys.executable, tools / "build_strings_bin_from_upstream.py",
             "--upstream", upstream / "src" / "strings_ch.c",
             "--charmap", tools / "charmap_runtime.txt",
             "--out", base])
        run([sys.executable, tools / "build_strings_bin.py",
             "--base", base,
             "--extra", tools / "zh_strings_extra.tsv",
             "--charmap", tools / "charmap_runtime.txt",
             "--out", project / "assets" / "strings.bin"])

    # 3. Extended charmap (text-only, from upstream charmap + GB2312).
    need(project / "pc_build", "project must contain the PC build tree")
    run([sys.executable, tools / "gen_charmap_gb2312.py",
         "--upstream-charmap", upstream / "charmap.txt",
         "--out", project / "pc_build" / "charmap.txt"])

    # 4. Font: use the upstream PNG, produce the port's latfont.
    font_dir = project / "pc_build" / "graphics" / "fonts"
    font_dir.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(upstream / "graphics" / "fonts" / "chinese.png", font_dir / "chinese.png")
    run([gbagfx, font_dir / "chinese.png", font_dir / "chinese.latfont"],
        cwd=project / "pc_build")

    # 5. a.pak: manifest reads latfont and strings.bin from the pc_build tree.
    pc_assets = project / "pc_build" / "assets"
    pc_assets.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(project / "assets" / "strings.bin", pc_assets / "strings.bin")
    run([sys.executable, tools / "build_assets.py",
         "--root", project / "pc_build",
         "--manifest", project / "assets" / "manifest.json",
         "--out", pc_assets / "a.pak"])

    # 6. The ESP32 build embeds esp32/assets as a FAT image.
    esp_assets = project / "esp32" / "assets"
    esp_assets.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(pc_assets / "a.pak", esp_assets / "a.pak")
    if args.update_tf_card:
        tf_assets = project / "firmware" / "tf_card" / "assets"
        tf_assets.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(pc_assets / "a.pak", tf_assets / "a.pak")

    print("\n=== generated files ===")
    for rel in FILES + (["firmware/tf_card/assets/a.pak"] if args.update_tf_card else []):
        p = project / rel
        print(f"{p.stat().st_size:>8}  {rel}")

    if args.reference:
        compare(args.reference, project)


if __name__ == "__main__":
    main()
