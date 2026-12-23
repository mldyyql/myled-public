#!/usr/bin/env python3
"""Regenerate the Xtensa data objects used by the MyLED ESP32 port.

The ESP32 build needs a set of game data objects that the normal GBA/PC build
produces with preproc + a C preprocessor + GNU as.  This script repeats those
steps with the Xtensa assembler.  It also generates the two objects that the
MyLED port used to keep as unexplained prebuilt binaries:

  * mplay_table.o  -- gMPlayTable + the four MusicPlayerTrack buffers
  * cries.o        -- gCryTable/gCryTable_Reverse + the cry tone data

Everything except ``aif2pcm`` (only needed when cry ``.bin`` files are missing)
comes from the supplied source tree.

The expected tree (``--root``) is a *prepared* pokeemerald tree, for example a
``pc_build`` directory after a PC build, that contains:

  charmap.txt, data/, include/, asm/, sound/,
  tools/preproc/preproc.exe,
  generated data/maps and data/layouts ``.inc`` files, and optionally
  sound/direct_sound_samples/cries/*.bin.

The MyLED-local zh charmap (146543 bytes, with the GB2312 block) must be used
for byte-compatible output; the upstream 60174-byte charmap is not enough.

Usage (Windows example):

  python gen_esp32_data.py ^
      --root C:\\work\\pokeemerald\\pc_build ^
      --out-dir C:\\work\\pokeemerald\\esp32\\data ^
      --xtensa-bin C:\\Espressif\\tools\\xtensa-esp-elf\\esp-14.2.0_20251107\\xtensa-esp-elf\\bin ^
      --cpp C:\\msys64\\mingw32\\bin\\i686-w64-mingw32-cpp.exe

The script never writes into ``--root``; all temporary files live in a private
directory under the system temp directory (or under ``--tmp-dir``).
"""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time


# Objects that come from data/*.s.  The last entry is not currently referenced
# by esp32/main/CMakeLists.txt, but it is generated for completeness.
REGULAR_OBJECTS = [
    "battle_ai_scripts",
    "battle_anim_scripts",
    "battle_scripts_1",
    "battle_scripts_2",
    "contest_ai_scripts",
    "event_scripts",
    "field_effect_scripts",
    "maps",
    "map_events",
    "mystery_event_script_cmd_table",
    "multiboot_ereader",
    "multiboot_berry_glitch_fix",
    "multiboot_pokemon_colosseum",
]
SPECIAL_OBJECTS = ["mplay_table", "cries"]
ALL_OBJECTS = REGULAR_OBJECTS + SPECIAL_OBJECTS

class ToolError(RuntimeError):
    pass


def add_exe_suffixes(path: pathlib.Path):
    """Return plausible executable locations for a path (Windows .exe)."""
    out = [path]
    if os.name == "nt" and path.suffix.lower() != ".exe":
        out.append(path.with_name(path.name + ".exe"))
    return out


def first_existing(candidates, what: str):
    tried = []
    for candidate in candidates:
        if not candidate:
            continue
        for path in add_exe_suffixes(pathlib.Path(candidate)):
            tried.append(str(path))
            if path.is_file():
                return path.resolve()
    raise ToolError("could not find %s; tried:\n  %s" % (what, "\n  ".join(tried)))


def find_as(args, root: pathlib.Path) -> pathlib.Path:
    if args.as_path:
        return first_existing([args.as_path], "Xtensa assembler")

    candidates = []
    if args.xtensa_bin:
        base = pathlib.Path(args.xtensa_bin)
        if base.is_file():
            candidates.append(base)
        candidates += [
            base / "xtensa-esp32s3-elf-as",
            base / "bin" / "xtensa-esp32s3-elf-as",
        ]
    esp_as = os.environ.get("ESP_AS")
    if esp_as:
        p = pathlib.Path(esp_as)
        if p.is_file():
            candidates.append(p)
        candidates += [p / "xtensa-esp32s3-elf-as", p / "bin" / "xtensa-esp32s3-elf-as"]
    found = shutil.which("xtensa-esp32s3-elf-as")
    if found:
        candidates.append(found)

    # Standard ESP-IDF install layouts (not tied to a particular user name).
    # glob() does not append .exe on Windows, so match both spellings.
    idf_tools = os.environ.get("IDF_TOOLS_PATH") or r"C:\Espressif"
    tool_roots = [pathlib.Path(idf_tools) / "tools" / "xtensa-esp-elf"]
    if os.environ.get("IDF_TOOLS_PATH"):
        tool_roots.append(
            pathlib.Path(os.environ["IDF_TOOLS_PATH"]) / "tools" / "xtensa-esp32s3-elf"
        )
    asm_patterns = (
        "*/xtensa-esp-elf/bin/xtensa-esp32s3-elf-as",
        "*/xtensa-esp-elf/bin/xtensa-esp32s3-elf-as.exe",
        "*/xtensa-esp32s3-elf/bin/xtensa-esp32s3-elf-as",
        "*/xtensa-esp32s3-elf/bin/xtensa-esp32s3-elf-as.exe",
    )
    for base in tool_roots:
        if base.is_dir():
            for pattern in asm_patterns:
                candidates.extend(sorted(base.glob(pattern)))
    return first_existing(candidates, "Xtensa assembler (use --as or --xtensa-bin)")


def find_cpp(args, xtensa_bin: pathlib.Path | None) -> tuple[pathlib.Path, list[str]]:
    """Return (cpp executable, extra arguments) for the preprocessing stage."""
    if args.cpp:
        return first_existing([args.cpp], "C preprocessor"), []

    candidates = []
    for env_name in ("POKE_CPP", "I686_CPP"):
        if os.environ.get(env_name):
            candidates.append(os.environ[env_name])
    found = shutil.which("i686-w64-mingw32-cpp")
    if found:
        candidates.append(found)
    msys_prefix = args.msys_prefix or os.environ.get("MSYS2_ROOT") or (r"C:\msys64" if os.name == "nt" else None)
    if msys_prefix:
        candidates += [
            pathlib.Path(msys_prefix) / "mingw32" / "bin" / "i686-w64-mingw32-cpp",
            pathlib.Path(msys_prefix) / "ucrt64" / "bin" / "x86_64-w64-mingw32-cpp",
        ]
    try:
        return first_existing(candidates, "32-bit C preprocessor (use --cpp)"), []
    except ToolError:
        if args.allow_xtensa_cpp and xtensa_bin:
            gcc = first_existing(
                [xtensa_bin / "xtensa-esp32s3-elf-gcc"], "Xtensa compiler for -E fallback"
            )
            return gcc, ["-E", "-x", "assembler-with-cpp"]
        raise


def find_preproc(args, root: pathlib.Path) -> pathlib.Path:
    candidates = []
    if args.preproc:
        candidates.append(args.preproc)
    candidates += [
        root / "tools" / "preproc" / "preproc",
        root / "pc_build" / "tools" / "preproc" / "preproc",
    ]
    return first_existing(candidates, "preproc (use --preproc)")


def find_charmap(args, root: pathlib.Path) -> pathlib.Path:
    if args.charmap:
        return pathlib.Path(args.charmap).resolve()
    for candidate in (root / "charmap.txt", root / "pc_build" / "charmap.txt"):
        if candidate.is_file():
            return candidate.resolve()
    raise ToolError("charmap.txt not found in %s (use --charmap)" % root)


def find_aif2pcm(args, root: pathlib.Path, required: bool):
    candidates = []
    if args.aif2pcm:
        candidates.append(args.aif2pcm)
    if os.environ.get("AIF2PCM"):
        candidates.append(os.environ["AIF2PCM"])
    candidates += [
        root / "tools" / "aif2pcm" / "aif2pcm",
        root / "pc_build" / "tools" / "aif2pcm" / "aif2pcm",
    ]
    found = shutil.which("aif2pcm")
    if found:
        candidates.append(found)
    try:
        return first_existing(candidates, "aif2pcm (use --aif2pcm)")
    except ToolError:
        if required:
            raise
        return None


def make_env(args, cpp: pathlib.Path | None) -> dict:
    env = os.environ.copy()
    prefix = []
    msys_prefix = args.msys_prefix or os.environ.get("MSYS2_ROOT") or (r"C:\msys64" if os.name == "nt" else None)
    if msys_prefix:
        for sub in ("mingw32/bin", "usr/bin"):
            d = pathlib.Path(msys_prefix) / sub
            if d.is_dir():
                prefix.append(str(d))
    if cpp is not None:
        prefix.append(str(cpp.parent))
    if prefix:
        env["PATH"] = os.pathsep.join(prefix + [env.get("PATH", "")])
    return env


def run_tool(cmd, cwd: pathlib.Path, env: dict, what: str, input_bytes=None):
    started = time.time()
    try:
        proc = subprocess.run(
            [str(x) for x in cmd],
            cwd=str(cwd),
            env=env,
            input=input_bytes,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
    except FileNotFoundError as exc:
        raise ToolError("%s: executable not found: %s" % (what, exc))
    if proc.returncode != 0:
        err = proc.stderr.decode("utf-8", "replace")
        out = proc.stdout.decode("utf-8", "replace")
        tail = (err or out)[-4000:]
        raise ToolError(
            "%s failed (exit %d)\ncommand: %s\n%s"
            % (what, proc.returncode, " ".join(str(x) for x in cmd), tail)
        )
    return proc.stdout, time.time() - started


def write_manifest(out_dir: pathlib.Path, rows: list[dict]):
    # A small, deterministic text manifest is useful when comparing a rebuild
    # against the artifacts checked into the overlay repository.
    manifest = out_dir / "datagen-manifest.txt"
    lines = []
    for row in sorted(rows, key=lambda r: r["name"]):
        lines.append(
            "%s\t%s\t%d\t%d\t%d\t%d"
            % (
                row["name"],
                row["sha256"],
                row["size"],
                row.get("rodata_size", -1),
                row.get("global_count", -1),
                row.get("reloc_count", -1),
            )
        )
    manifest.write_text("\n".join(lines) + "\n", encoding="ascii")
    return manifest


def elf_section_sizes(path: pathlib.Path):
    """Minimal ELF32 section reader (all game objects are little endian)."""
    data = path.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 1:
        return {}
    e_shoff = int.from_bytes(data[0x20:0x24], "little")
    e_shentsize = int.from_bytes(data[0x2E:0x30], "little")
    e_shnum = int.from_bytes(data[0x30:0x32], "little")
    e_shstrndx = int.from_bytes(data[0x32:0x34], "little")
    sections = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        sh_name = int.from_bytes(data[off : off + 4], "little")
        sh_type = int.from_bytes(data[off + 4 : off + 8], "little")
        sh_offset = int.from_bytes(data[off + 16 : off + 20], "little")
        sh_size = int.from_bytes(data[off + 20 : off + 24], "little")
        sections.append((sh_name, sh_type, sh_offset, sh_size))
    if not sections:
        return {}
    strtab_off = sections[e_shstrndx][2]
    out = {}
    for sh_name, sh_type, _sh_offset, sh_size in sections:
        end = data.find(b"\0", strtab_off + sh_name)
        name = data[strtab_off + sh_name : end].decode("latin-1")
        out[name] = {"size": sh_size, "type": sh_type}
    return out


def count_relocs(path: pathlib.Path) -> int:
    data = path.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 1:
        return -1
    e_shoff = int.from_bytes(data[0x20:0x24], "little")
    e_shentsize = int.from_bytes(data[0x2E:0x30], "little")
    e_shnum = int.from_bytes(data[0x30:0x32], "little")
    total = 0
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        sh_type = int.from_bytes(data[off + 4 : off + 8], "little")
        sh_size = int.from_bytes(data[off + 20 : off + 24], "little")
        sh_entsize = int.from_bytes(data[off + 36 : off + 40], "little")
        if sh_type in (4, 9) and sh_entsize:
            total += sh_size // sh_entsize
    return total


def count_global_symbols(nm: pathlib.Path | None, obj: pathlib.Path) -> int:
    if nm is None:
        return -1
    proc = subprocess.run(
        [str(nm), "--defined-only", str(obj)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if proc.returncode != 0:
        return -1
    count = 0
    for line in proc.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[-2].isupper() and parts[-2] not in ("U",):
            count += 1
    return count


def explain_output(obj: pathlib.Path, nm: pathlib.Path | None):
    sections = elf_section_sizes(obj)
    rodata = sections.get(".rodata", sections.get("script_data", {})).get("size", -1)
    return {
        "size": obj.stat().st_size,
        "rodata_size": rodata,
        "global_count": count_global_symbols(nm, obj),
        "reloc_count": count_relocs(obj),
    }


def regular_object(root, out_dir, name, tools, temp_dir, env, rodata_objects):
    src_rel = "data/%s.s" % name
    src = root / src_rel
    if not src.is_file():
        raise ToolError("missing source: %s" % src)

    first, _ = run_tool(
        [tools["preproc"], src_rel, str(tools["charmap"])],
        cwd=root,
        env=env,
        what="preproc(pass1) %s" % name,
    )
    cpp_cmd = [tools["cpp"]] + tools["cpp_args"] + ["-I", "include"]
    second, _ = run_tool(
        cpp_cmd, cwd=root, env=env, input_bytes=first, what="cpp %s" % name
    )
    third, _ = run_tool(
        [tools["preproc"], "-ie", src_rel, str(tools["charmap"])],
        cwd=root,
        env=env,
        input_bytes=second,
        what="preproc(pass2) %s" % name,
    )
    # Same text substitution as Makefile_pc's ASM_PSEUDO_OP_CONV.  Doing it in
    # Python keeps the tool independent of MSYS2 sed.
    third = third.replace(b".4byte", b".int").replace(b".2byte", b".short")
    if name in rodata_objects:
        # Preserve the memory layout of the currently shipped ESP32 objects:
        # these files use ".section script_data, \"aw\"" upstream, but the
        # private ESP32 artifacts were linked as read-only flash data.
        third, count = re.subn(
            rb'\.section\s+script_data\s*,\s*"aw"',
            b".section .rodata",
            third,
        )
        if count == 0:
            raise ToolError(
                "%s: --rodata-objects requested but no "
                "'.section script_data, \"aw\"' was found" % name
            )
    temp_s = temp_dir / ("%s.s" % name)
    temp_s.write_bytes(third)
    out = out_dir / ("%s.o" % name)
    as_cmd = [
        tools["as"],
        "--defsym",
        "MODERN=1",
        "--defsym",
        "PORTABLE=1",
        "--defsym",
        "UBFIX=1",
        "-I",
        ".",
        "-o",
        str(out),
        str(temp_s),
    ]
    run_tool(as_cmd, cwd=root, env=env, what="as %s" % name)
    return out


def berry_fix_object(root, out_dir, tools, temp_dir, env):
    """Build the 0x3bf4-byte Berry Fix multiboot payload.

    data/multiboot_berry_glitch_fix.s has the .incbin commented out upstream,
    but the currently shipped ESP32 object contains the payload.  Reproduce
    that object from data/mb_berry_fix.gba; no --defsym is used so the output
    is byte-identical to the existing artifact.
    """
    payload = root / "data" / "mb_berry_fix.gba"
    if not payload.is_file():
        raise ToolError("missing %s" % payload)
    wrapper = temp_dir / "multiboot_berry_glitch_fix.s"
    wrapper.write_text(
        "/* Generated by gen_esp32_data.py -- legacy Berry Fix payload. */\n"
        "    .section .rodata\n"
        "    .global gMultiBootProgram_BerryGlitchFix_Start\n"
        "gMultiBootProgram_BerryGlitchFix_Start:\n"
        '    .incbin "data/mb_berry_fix.gba"\n'
        "    .global gMultiBootProgram_BerryGlitchFix_End\n"
        "gMultiBootProgram_BerryGlitchFix_End:\n",
        encoding="ascii",
    )
    out = out_dir / "multiboot_berry_glitch_fix.o"
    run_tool(
        [tools["as"], "-I", ".", "-o", str(out), str(wrapper)],
        cwd=root,
        env=env,
        what="as multiboot_berry_glitch_fix (with payload)",
    )
    return out


def mplay_wrapper_source() -> str:
    # The C file m4a.c omits these buffers when PLATFORM_ESP32 is defined, so
    # mplay_table.o has to supply them.  gNumMusicPlayers/gMaxLines are
    # normally linker-script constants on GBA/PC.
    return """\
/* Generated by gen_esp32_data.py -- do not edit. */
.include "asm/macros/m4a.inc"

.section .bss
.align 2
.global gMPlayTrack_BGM
.size gMPlayTrack_BGM, 0x320
gMPlayTrack_BGM:
    .space 0x320
.global gMPlayTrack_SE1
.size gMPlayTrack_SE1, 0xf0
gMPlayTrack_SE1:
    .space 0xf0
.global gMPlayTrack_SE2
.size gMPlayTrack_SE2, 0x2d0
gMPlayTrack_SE2:
    .space 0x2d0
.global gMPlayTrack_SE3
.size gMPlayTrack_SE3, 0x50
gMPlayTrack_SE3:
    .space 0x50

.section .rodata
.include "sound/music_player_table.inc"

.global gNumMusicPlayers
.equiv gNumMusicPlayers, 4
.global gMaxLines
.equiv gMaxLines, 0
"""


def cry_table_labels(root: pathlib.Path):
    text = (root / "sound" / "cry_tables.inc").read_text(encoding="utf-8", errors="replace")
    labels = re.findall(r"^\s*cry\s+(Cry_[A-Za-z0-9_]+)\s*$", text, re.MULTILINE)
    return labels


def cry_sample_descriptors(root: pathlib.Path):
    """Extract (Cry_ label, .incbin path) pairs from direct_sound_data.inc."""
    path = root / "sound" / "direct_sound_data.inc"
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    pairs = []
    label_re = re.compile(r"^\s*(Cry_[A-Za-z0-9_]+)::\s*$")
    incbin_re = re.compile(r'^\s*\.incbin\s+"([^"]+)"')
    for i, line in enumerate(lines):
        m = label_re.match(line)
        if not m:
            continue
        for j in range(i + 1, min(i + 4, len(lines))):
            n = incbin_re.match(lines[j])
            if n:
                pairs.append((m.group(1), n.group(1)))
                break
    return pairs


def cry_data_include(temp_dir: pathlib.Path, pairs, bin_paths):
    """Create the cry-tone-only part of direct_sound_data.inc."""
    out = temp_dir / "cries_data.inc"
    lines = ["/* Generated by gen_esp32_data.py -- do not edit. */"]
    for label, rel in pairs:
        lines.append("")
        lines.append("    .align 2")
        lines.append("%s: ; .global %s" % (label, label))
        lines.append('    .incbin "%s"' % bin_paths[rel].as_posix())
    out.write_text("\n".join(lines) + "\n", encoding="ascii")
    return out


def resolve_cry_bins(root, args, pairs, temp_dir, env, aif2pcm):
    wanted = [rel for _label, rel in pairs]
    bin_paths = {}
    missing = []
    for rel in wanted:
        basename = pathlib.PurePosixPath(rel).name
        if args.cry_bin_dir:
            candidate = pathlib.Path(args.cry_bin_dir) / basename
            if candidate.is_file():
                bin_paths[rel] = candidate.resolve()
                continue
        candidate = root / rel
        if candidate.is_file():
            bin_paths[rel] = candidate.resolve()
            continue
        missing.append(rel)

    if missing:
        if aif2pcm is None:
            raise ToolError(
                "%d cry .bin files are missing and aif2pcm was not found; "
                "pass --cry-bin-dir or --aif2pcm" % len(missing)
            )
        out_dir = temp_dir / "cry_bins"
        out_dir.mkdir(parents=True, exist_ok=True)
        print("  converting %d cry .aif files with aif2pcm..." % len(missing))
        for rel in missing:
            src = root / pathlib.PurePosixPath(rel).with_suffix(".aif")
            if not src.is_file():
                raise ToolError("missing cry source: %s" % src)
            dst = out_dir / pathlib.PurePosixPath(rel).name
            run_tool(
                [aif2pcm, src, dst, "--compress"],
                cwd=root,
                env=env,
                what="aif2pcm %s" % src.name,
            )
            bin_paths[rel] = dst.resolve()
    return bin_paths


def build_special_object(root, out_dir, name, tools, temp_dir, env, args):
    if name == "mplay_table":
        wrapper = temp_dir / "mplay_table.s"
        wrapper.write_text(mplay_wrapper_source(), encoding="ascii")
    elif name == "cries":
        pairs = cry_sample_descriptors(root)
        table_labels = cry_table_labels(root)
        found_labels = [label for label, _rel in pairs]
        if table_labels != found_labels:
            missing = sorted(set(table_labels) - set(found_labels))
            extra = sorted(set(found_labels) - set(table_labels))
            raise ToolError(
                "cry table/sample mismatch (missing=%s extra=%s)"
                % (missing[:5], extra[:5])
            )
        # Only resolve aif2pcm eagerly if a sample is actually missing below;
        # this keeps the common "prebuilt .bin" path toolchain-free.
        try:
            aif2pcm = find_aif2pcm(args, root, required=False)
        except ToolError:
            aif2pcm = None
        bin_paths = resolve_cry_bins(root, args, pairs, temp_dir, env, aif2pcm)
        print("  cry samples: %d (source=%s)" % (len(pairs), "aif/bin tree"))
        include = cry_data_include(temp_dir, pairs, bin_paths)
        wrapper = temp_dir / "cries.s"
        wrapper.write_text(
            "/* Generated by gen_esp32_data.py -- do not edit. */\n"
            '.include "asm/macros/music_voice.inc"\n'
            ".section .rodata\n"
            '.include "sound/cry_tables.inc"\n'
            '.include "%s"\n' % include.as_posix(),
            encoding="ascii",
        )
    else:
        raise ToolError("unknown special object: %s" % name)

    # These wrappers only use assembly macros; a single preproc pass expands
    # the .include files and turns "label::" into a global label.  No C
    # preprocessor or charmap-dependent .string data is involved.
    pre, _ = run_tool(
        [tools["preproc"], str(wrapper.resolve()), str(tools["charmap"])],
        cwd=root,
        env=env,
        what="preproc %s" % name,
    )
    pre = pre.replace(b".4byte", b".int").replace(b".2byte", b".short")
    temp_s = temp_dir / ("%s.pre.s" % name)
    temp_s.write_bytes(pre)
    out = out_dir / ("%s.o" % name)
    run_tool(
        [
            tools["as"],
            "-I",
            ".",
            "-o",
            str(out),
            str(temp_s),
        ],
        cwd=root,
        env=env,
        what="as %s" % name,
    )
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", required=True, help="prepared pokeemerald/PC-build tree")
    ap.add_argument("--out-dir", required=True, help="directory for the generated .o files")
    ap.add_argument(
        "--objects",
        default="all",
        help="comma-separated object names, or 'all' (default: all)",
    )
    ap.add_argument("--as", dest="as_path", help="path to xtensa-esp32s3-elf-as")
    ap.add_argument("--xtensa-bin", help="directory containing the Xtensa toolchain, or the assembler itself")
    ap.add_argument("--cpp", help="32-bit C preprocessor (default: i686-w64-mingw32-cpp)")
    ap.add_argument("--msys-prefix", help=r"MSYS2 root (default: C:\msys64 on Windows)")
    ap.add_argument("--preproc", help="preproc executable (default: <root>/tools/preproc/preproc.exe)")
    ap.add_argument("--charmap", help="charmap file (default: <root>/charmap.txt)")
    ap.add_argument("--aif2pcm", help="aif2pcm executable (used when cry .bin files are missing)")
    ap.add_argument("--cry-bin-dir", help="directory containing already-converted cry .bin files")
    ap.add_argument(
        "--rodata-objects",
        default="",
        help=(
            "comma-separated regular objects whose 'script_data' section should "
            "be emitted as .rodata (use 'all' for every regular object). "
            "The current private ESP32 artifacts use .rodata for all of them "
            "except event_scripts."
        ),
    )
    ap.add_argument(
        "--include-berry-fix-data",
        action="store_true",
        help=(
            "for multiboot_berry_glitch_fix.o, include data/mb_berry_fix.gba "
            "even though the upstream .s currently comments out its .incbin; "
            "this reproduces the currently shipped ESP32 object"
        ),
    )
    ap.add_argument("--jobs", type=int, default=1, help="parallel regular-object jobs (default: 1)")
    ap.add_argument(
        "--tmp-dir",
        help=(
            "parent directory for temporary files (default: a fresh directory "
            "under --out-dir; this avoids 32-bit PC tools failing to create "
            "output files in the system temp directory)"
        ),
    )
    ap.add_argument("--keep-temp", action="store_true", help="keep temporary files for debugging")
    ap.add_argument(
        "--allow-xtensa-cpp",
        action="store_true",
        help="fall back to 'xtensa-gcc -E -x assembler-with-cpp' when no 32-bit cpp exists",
    )
    ap.add_argument("--no-manifest", action="store_true", help="do not write datagen-manifest.txt")
    args = ap.parse_args(argv)

    root = pathlib.Path(args.root).resolve()
    out_dir = pathlib.Path(args.out_dir).resolve()
    if not (root / "data").is_dir():
        raise ToolError("--root does not look like a game tree (no data/): %s" % root)
    if not (root / "sound").is_dir():
        raise ToolError("--root does not look like a game tree (no sound/): %s" % root)
    out_dir.mkdir(parents=True, exist_ok=True)

    if args.objects.strip().lower() == "all":
        selected = list(ALL_OBJECTS)
    else:
        selected = [x.strip() for x in args.objects.split(",") if x.strip()]
        unknown = [x for x in selected if x not in ALL_OBJECTS]
        if unknown:
            raise ToolError("unknown objects: %s" % ", ".join(unknown))
    if args.rodata_objects.strip().lower() == "all":
        rodata_objects = set(REGULAR_OBJECTS)
    else:
        rodata_objects = {
            x.strip() for x in args.rodata_objects.split(",") if x.strip()
        }
        unknown = sorted(rodata_objects - set(REGULAR_OBJECTS))
        if unknown:
            raise ToolError("--rodata-objects has unknown objects: %s" % ", ".join(unknown))

    as_exe = find_as(args, root)
    nm_candidate = as_exe.with_name(as_exe.name.replace("xtensa-esp32s3-elf-as", "xtensa-esp32s3-elf-nm"))
    nm_exe = nm_candidate if nm_candidate.is_file() else None

    preproc_exe = find_preproc(args, root)
    charmap = find_charmap(args, root)
    cpp_exe = None
    cpp_args = []
    if any(name in REGULAR_OBJECTS for name in selected):
        cpp_exe, cpp_args = find_cpp(args, as_exe.parent)
    env = make_env(args, cpp_exe)
    tools = {
        "as": as_exe,
        "nm": nm_exe,
        "preproc": preproc_exe,
        "charmap": charmap,
        "cpp": cpp_exe,
        "cpp_args": cpp_args,
    }

    tmp_root = pathlib.Path(args.tmp_dir).resolve() if args.tmp_dir else out_dir
    tmp_root.mkdir(parents=True, exist_ok=True)
    temp_dir = pathlib.Path(tempfile.mkdtemp(prefix=".datagen-", dir=str(tmp_root)))

    print("root:      %s" % root)
    print("out:       %s" % out_dir)
    print("preproc:   %s" % preproc_exe)
    print("charmap:   %s (%d bytes, sha256 %s)" % (charmap, charmap.stat().st_size, hashlib.sha256(charmap.read_bytes()).hexdigest()[:16]))
    if cpp_exe:
        print("cpp:       %s %s" % (cpp_exe, " ".join(cpp_args)))
    print("as:        %s" % as_exe)
    print("temp:      %s" % temp_dir)

    rows = []
    regular = [n for n in selected if n in REGULAR_OBJECTS]
    special = [n for n in selected if n in SPECIAL_OBJECTS]

    try:
        def do_regular(name):
            if name == "multiboot_berry_glitch_fix" and args.include_berry_fix_data:
                out = berry_fix_object(root, out_dir, tools, temp_dir, env)
            else:
                out = regular_object(
                    root, out_dir, name, tools, temp_dir, env, rodata_objects
                )
            info = explain_output(out, nm_exe)
            print("  %-36s size=%-9d rodata=%-8d globals=%-5d relocs=%-5d"
                  % (name, info["size"], info["rodata_size"], info["global_count"], info["reloc_count"]))
            return name, info

        if regular:
            if args.jobs > 1:
                with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
                    for name, info in pool.map(do_regular, regular):
                        rows.append({
                            "name": name,
                            "sha256": hashlib.sha256((out_dir / (name + ".o")).read_bytes()).hexdigest(),
                            **info,
                        })
            else:
                for name in regular:
                    name, info = do_regular(name)
                    rows.append({
                        "name": name,
                        "sha256": hashlib.sha256((out_dir / (name + ".o")).read_bytes()).hexdigest(),
                        **info,
                    })

        for name in special:
            out = build_special_object(root, out_dir, name, tools, temp_dir, env, args)
            info = explain_output(out, nm_exe)
            print("  %-36s size=%-9d rodata=%-8d globals=%-5d relocs=%-5d"
                  % (name, info["size"], info["rodata_size"], info["global_count"], info["reloc_count"]))
            rows.append({
                "name": name,
                "sha256": hashlib.sha256(out.read_bytes()).hexdigest(),
                **info,
            })
    finally:
        if args.keep_temp:
            print("kept temp: %s" % temp_dir)
        else:
            shutil.rmtree(temp_dir, ignore_errors=True)

    if not args.no_manifest:
        manifest = write_manifest(out_dir, rows)
        print("manifest:  %s" % manifest)
    print("done.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except ToolError as exc:
        sys.stderr.write("error: %s\n" % exc)
        sys.exit(1)
