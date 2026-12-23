#!/usr/bin/env python3
"""Verify the Xtensa data objects / sound blob used by the ESP32 build.

Checks:
  * 32-bit little-endian Xtensa ELF (e_machine 94) for every object
  * required global symbols for the game data objects
  * counts for the generated cry tables and mplay buffers
  * optional byte/symbol comparison against a reference object directory
  * optionally an assembled songs_blob.o against the songs blob size

Example:
  python verify_esp32_inputs.py ^
      --data-dir out\\all ^
      --reference-dir pokeemerald-esp32-myled\\esp32\\data ^
      --sound-blob out\\sound\\songs_blob.o --songs-bin out\\sound\\songs.bin
"""

from __future__ import annotations

import argparse
import hashlib
import pathlib
import struct
import sys


EXPECTED_SYMBOLS = {
    "battle_ai_scripts": ["gBattleAI_ScriptsTable"],
    "battle_anim_scripts": [
        "gBattleAnims_General",
        "gBattleAnims_Moves",
        "gBattleAnims_Special",
        "gBattleAnims_StatusConditions",
    ],
    "battle_scripts_1": ["gBattleScriptsForMoveEffects"],
    "battle_scripts_2": [
        "gBattlescriptsForBallThrow",
        "gBattlescriptsForRunningByItem",
        "gBattlescriptsForSafariActions",
        "gBattlescriptsForUsingItem",
    ],
    "contest_ai_scripts": ["gContestAI_ScriptsTable"],
    "event_scripts": ["gSpecialVars", "gStdScripts", "EventScript_WhiteOut"],
    "field_effect_scripts": ["gFieldEffectScriptPointers"],
    "maps": ["gMapGroup_Dungeons", "gMapGroup_IndoorLittleroot"],
    "map_events": ["AbandonedShip_CaptainsOffice_MapEvents"],
    "mystery_event_script_cmd_table": [
        "gMysteryEventScriptCmdTable",
        "gMysteryEventScriptCmdTableEnd",
    ],
    "multiboot_ereader": [
        "gMultiBootProgram_EReader_Start",
        "gMultiBootProgram_EReader_End",
    ],
    "multiboot_berry_glitch_fix": [
        "gMultiBootProgram_BerryGlitchFix_Start",
        "gMultiBootProgram_BerryGlitchFix_End",
    ],
    "multiboot_pokemon_colosseum": [
        "gMultiBootProgram_PokemonColosseum_Start",
        "gMultiBootProgram_PokemonColosseum_End",
    ],
    "mplay_table": [
        "gMPlayTable",
        "gMPlayTrack_BGM",
        "gMPlayTrack_SE1",
        "gMPlayTrack_SE2",
        "gMPlayTrack_SE3",
        "gNumMusicPlayers",
        "gMaxLines",
    ],
    "cries": ["gCryTable", "gCryTable_Reverse", "Cry_Bulbasaur", "Cry_Chimecho"],
}

EXPECTED_OBJECTS = list(EXPECTED_SYMBOLS.keys())


class Elf32:
    def __init__(self, path: pathlib.Path):
        self.path = path
        self.raw = path.read_bytes()
        raw = self.raw
        if raw[:4] != b"\x7fELF":
            raise ValueError("not an ELF file")
        self.elf_class = raw[4]
        self.endian = raw[5]
        self.e_type = self.u16(16)
        self.e_machine = self.u16(18)
        self.e_shoff = self.u32(0x20)
        self.e_shentsize = self.u16(0x2E)
        self.e_shnum = self.u16(0x30)
        self.e_shstrndx = self.u16(0x32)
        self.sections = []
        for i in range(self.e_shnum):
            off = self.e_shoff + i * self.e_shentsize
            sh = {
                "name_off": self.u32(off),
                "type": self.u32(off + 4),
                "flags": self.u32(off + 8),
                "offset": self.u32(off + 16),
                "size": self.u32(off + 20),
                "link": self.u32(off + 24),
                "info": self.u32(off + 28),
                "entsize": self.u32(off + 36),
            }
            self.sections.append(sh)
        self.section_names = {}
        if self.e_shnum:
            strtab = self.sections[self.e_shstrndx]
            for i, sh in enumerate(self.sections):
                name = self.cstr(strtab["offset"] + sh["name_off"])
                self.section_names[i] = name
        self.symbols = self._read_symbols()

    def u16(self, off):
        return struct.unpack_from("<H", self.raw, off)[0]

    def u32(self, off):
        return struct.unpack_from("<I", self.raw, off)[0]

    def cstr(self, off):
        end = self.raw.find(b"\0", off)
        return self.raw[off:end].decode("latin-1")

    def _read_symbols(self):
        syms = []
        for sh in self.sections:
            if sh["type"] != 2:  # SHT_SYMTAB
                continue
            strtab = self.sections[sh["link"]]
            count = sh["size"] // 16
            for i in range(count):
                off = sh["offset"] + i * 16
                st_name = self.u32(off)
                st_value = self.u32(off + 4)
                st_size = self.u32(off + 8)
                st_info = self.raw[off + 12]
                st_shndx = self.u16(off + 14)
                syms.append(
                    {
                        "name": self.cstr(strtab["offset"] + st_name),
                        "value": st_value,
                        "size": st_size,
                        "bind": st_info >> 4,
                        "type": st_info & 0xF,
                        "shndx": st_shndx,
                    }
                )
        return syms

    def section(self, name):
        for i, sh in enumerate(self.sections):
            if self.section_names.get(i) == name:
                return sh
        return None

    def section_bytes(self, name):
        sh = self.section(name)
        if sh is None:
            return None
        return self.raw[sh["offset"] : sh["offset"] + sh["size"]]

    def data_section(self):
        for name in (".rodata", "script_data"):
            sh = self.section(name)
            if sh is not None and sh["size"]:
                return name, sh
        for name in (".rodata", "script_data"):
            sh = self.section(name)
            if sh is not None:
                return name, sh
        return None, None

    def reloc_count(self):
        total = 0
        for sh in self.sections:
            if sh["type"] in (4, 9) and sh["entsize"]:
                total += sh["size"] // sh["entsize"]
        return total

    def defined(self):
        return [s for s in self.symbols if s["shndx"] != 0 and s["name"]]

    def globals(self):
        return [
            s
            for s in self.defined()
            if s["bind"] == 1 and s["type"] != 4  # not STT_FILE
        ]


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_object(path: pathlib.Path, reference: pathlib.Path | None, errors: list[str]):
    try:
        elf = Elf32(path)
    except Exception as exc:
        errors.append("%s: %s" % (path.name, exc))
        return

    if elf.elf_class != 1:
        errors.append("%s: ELF is not 32-bit" % path.name)
    if elf.e_machine != 94:
        errors.append("%s: e_machine=%d, expected EM_XTENSA(94)" % (path.name, elf.e_machine))
    if elf.endian != 1:
        errors.append("%s: not little-endian" % path.name)

    name = path.stem
    globals_by_name = {s["name"]: s for s in elf.globals()}
    for wanted in EXPECTED_SYMBOLS.get(name, []):
        if wanted not in globals_by_name:
            errors.append("%s: missing global symbol %s" % (path.name, wanted))

    sec_name, sec = elf.data_section()
    data_size = sec["size"] if sec else 0
    print(
        "%-36s %9d bytes  ELF32/xtensa  data=%-7d  globals=%-5d  relocs=%-5d  sha256=%s"
        % (
            path.name,
            path.stat().st_size,
            data_size,
            len(elf.globals()),
            elf.reloc_count(),
            sha256(path)[:16],
        )
    )

    if name == "mplay_table":
        sizes = {s["name"]: s["size"] for s in elf.symbols}
        expected_sizes = {
            "gMPlayTrack_BGM": 0x320,
            "gMPlayTrack_SE1": 0xF0,
            "gMPlayTrack_SE2": 0x2D0,
            "gMPlayTrack_SE3": 0x50,
        }
        for sym, size in expected_sizes.items():
            if sizes.get(sym) != size:
                errors.append(
                    "mplay_table.o: %s size=%s, expected %#x"
                    % (sym, sizes.get(sym), size)
                )
        abs_syms = {s["name"]: s["value"] for s in elf.symbols}
        if abs_syms.get("gNumMusicPlayers") != 4 or abs_syms.get("gMaxLines") != 0:
            errors.append("mplay_table.o: bad gNumMusicPlayers/gMaxLines values")

    if name == "cries":
        cry_symbols = [s for s in elf.defined() if s["name"].startswith("Cry_")]
        if len(cry_symbols) != 388:
            errors.append("cries.o: %d Cry_* symbols, expected 388" % len(cry_symbols))
        values = {s["name"]: s["value"] for s in elf.symbols}
        if values.get("gCryTable") != 0 or values.get("gCryTable_Reverse") != 0x1230:
            errors.append("cries.o: unexpected gCryTable/gCryTable_Reverse offsets")
        if data_size != 0x1905E7:
            errors.append("cries.o: data size %#x, expected 0x1905e7" % data_size)

    if reference is not None and reference.is_file():
        try:
            ref = Elf32(reference)
        except Exception as exc:
            errors.append("%s reference: %s" % (path.name, exc))
            return
        ref_name, ref_sec = ref.data_section()
        gen_bytes = elf.section_bytes(sec_name) if sec_name else b""
        ref_bytes = ref.section_bytes(ref_name) if ref_name else b""
        if gen_bytes != ref_bytes:
            note = ""
            if gen_bytes is not None and ref_bytes is not None and len(gen_bytes) == len(ref_bytes):
                note = " (same length, bytes differ)"
            else:
                note = " (length %d vs %d)" % (len(gen_bytes or b""), len(ref_bytes or b""))
            print(
                "  -> reference %s: data section differs%s; section names %r vs %r"
                % (reference.name, note, sec_name, ref_name)
            )
        elif sec_name != ref_name:
            print(
                "  -> reference %s: identical data bytes but section name %r vs %r"
                % (reference.name, sec_name, ref_name)
            )
        else:
            gen_syms = sorted(s["name"] for s in elf.defined())
            ref_syms = sorted(s["name"] for s in ref.defined())
            if gen_syms == ref_syms and sha256(path) == sha256(reference):
                print("  -> reference %s: byte-identical" % reference.name)
            elif gen_syms == ref_syms:
                print("  -> reference %s: same data/symbols, different file layout" % reference.name)
            else:
                missing = sorted(set(ref_syms) - set(gen_syms))
                extra = sorted(set(gen_syms) - set(ref_syms))
                print(
                    "  -> reference %s: data section identical; symbols differ "
                    "(missing=%d, extra=%d)" % (reference.name, len(missing), len(extra))
                )
    return elf


def verify_sound(blob: pathlib.Path, songs_bin: pathlib.Path | None, errors: list[str]):
    try:
        elf = Elf32(blob)
    except Exception as exc:
        errors.append("%s: %s" % (blob.name, exc))
        return
    if elf.elf_class != 1 or elf.e_machine != 94 or elf.endian != 1:
        errors.append("%s: not 32-bit little-endian Xtensa ELF" % blob.name)
    syms = {s["name"]: s for s in elf.symbols}
    for wanted in ("gSoundSongsBlob", "gSoundSongsBlobEnd"):
        if wanted not in syms:
            errors.append("%s: missing %s" % (blob.name, wanted))
    sec_name, sec = elf.data_section()
    size = sec["size"] if sec else 0
    print(
        "%-36s %9d bytes  ELF32/xtensa  data=%-7d  sha256=%s"
        % (blob.name, blob.stat().st_size, size, sha256(blob)[:16])
    )
    if "gSoundSongsBlob" in syms and "gSoundSongsBlobEnd" in syms:
        blob_len = syms["gSoundSongsBlobEnd"]["value"] - syms["gSoundSongsBlob"]["value"]
        if songs_bin is not None:
            want = songs_bin.stat().st_size
            if blob_len != want:
                errors.append(
                    "%s: symbol span %d != songs.bin size %d" % (blob.name, blob_len, want)
                )


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--data-dir", required=True, help="directory with generated data .o files")
    ap.add_argument("--reference-dir", help="optional reference directory (e.g. current esp32/data)")
    ap.add_argument("--objects", default="all", help="comma-separated object names or 'all'")
    ap.add_argument("--sound-blob", help="assembled songs_blob.o to verify")
    ap.add_argument("--songs-bin", help="songs.bin for the sound blob size check")
    args = ap.parse_args(argv)

    data_dir = pathlib.Path(args.data_dir)
    if args.objects == "all":
        objects = EXPECTED_OBJECTS
    else:
        objects = [x.strip() for x in args.objects.split(",") if x.strip()]
    errors = []
    for name in objects:
        path = data_dir / (name + ".o")
        if not path.is_file():
            errors.append("missing object: %s" % path)
            continue
        reference = None
        if args.reference_dir:
            reference = pathlib.Path(args.reference_dir) / (name + ".o")
        verify_object(path, reference, errors)

    if args.sound_blob:
        songs = pathlib.Path(args.songs_bin) if args.songs_bin else None
        verify_sound(pathlib.Path(args.sound_blob), songs, errors)

    if errors:
        print("\nFAILED:")
        for error in errors:
            print("  - %s" % error)
        return 1
    print("\nOK: all checked objects are 32-bit Xtensa ELF with the required symbols.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
