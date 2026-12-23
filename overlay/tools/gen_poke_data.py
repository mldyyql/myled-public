#!/usr/bin/env python3
"""Generate bot/gui data files from the game's own Gen 3 tables.

Outputs:
  tools/poke_data.h        - minimal tables used by tools/trade_bot.c
  tools/poke_species.tsv   - full Gen 3 species info for the Qt GUI
  tools/poke_moves.tsv     - move names / type / power / accuracy / pp
  tools/poke_items.tsv     - item names
  tools/poke_abilities.tsv - ability names

Chinese display names come from tools/zh_strings.tsv (English name -> Chinese
name, extracted from the game's own translation table), matched by the English
display name.
"""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")


def load_zh():
    zh = {}
    path = ROOT / "tools/zh_strings.tsv"
    if path.exists():
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            if "\t" in line:
                k, v = line.split("\t", 1)
                zh[k.strip()] = v.strip()
    return zh


def cstr(s):
    out = []
    for ch in s:
        o = ord(ch)
        if ch == '"' or ch == "\\":
            out.append("\\" + ch)
        elif 32 <= o < 127:
            out.append(ch)
        else:
            out.append("?")
    return '"' + "".join(out) + '"'


def tsv_clean(s):
    return s.replace("\t", " ").replace("\n", " ").strip()


def main():
    zh = load_zh()

    species_defs = {m.group(1): int(m.group(2))
                    for m in re.finditer(r"#define\s+(SPECIES_\w+)\s+(\d+)", read("include/constants/species.h"))}
    species_names = {m.group(1): m.group(2)
                     for m in re.finditer(r"\[(SPECIES_\w+)\]\s*=\s*_\(\"([^\"]*)\"\)",
                                          read("src/data/text/species_names.h"))}
    move_defs = {m.group(1): int(m.group(2))
                 for m in re.finditer(r"#define\s+(MOVE_\w+)\s+(\d+)", read("include/constants/moves.h"))}
    move_names = {m.group(1): m.group(2)
                  for m in re.finditer(r"\[(MOVE_\w+)\]\s*=\s*_\(\"([^\"]*)\"\)",
                                       read("src/data/text/move_names.h"))}
    ability_defs = {m.group(1): int(m.group(2))
                    for m in re.finditer(r"#define\s+(ABILITY_\w+)\s+(\d+)", read("include/constants/abilities.h"))}
    ability_names = {m.group(1): m.group(2)
                     for m in re.finditer(r"\[(ABILITY_\w+)\]\s*=\s*_\(\"([^\"]*)\"\)",
                                          read("src/data/text/abilities.h"))}
    growth_map = {m.group(1): int(m.group(2))
                  for m in re.finditer(r"#define\s+(GROWTH_\w+)\s+(\d+)", read("include/constants/pokemon.h"))}

    item_defs = {m.group(1): int(m.group(2))
                 for m in re.finditer(r"#define\s+(ITEM_\w+)\s+(\d+)", read("include/constants/items.h"))}
    item_names = {}
    for m in re.finditer(r"\[(ITEM_\w+)\]\s*=\s*\{(.*?)\n    \},", read("src/data/items.h"), re.S):
        nm = re.search(r"\.name\s*=\s*_\(\"([^\"]*)\"\)", m.group(2))
        if nm:
            item_names[m.group(1)] = nm.group(1)

    info = read("src/data/pokemon/species_info.h")
    entries = {}
    for m in re.finditer(r"\[(SPECIES_\w+)\]\s*=\s*\{(.*?)(?=\n\s*\[SPECIES_|\Z)", info, re.S):
        entries[m.group(1)] = m.group(2)

    def num(block, field, default=0):
        m = re.search(r"\." + field + r"\s*=\s*([^,\n}]+)", block)
        if not m:
            return default
        v = m.group(1).strip()
        try:
            return int(v, 0)
        except ValueError:
            return default

    def list_field(block, field, count=2):
        m = re.search(r"\." + field + r"\s*=\s*\{([^}]*)\}", block)
        if not m:
            return ["NONE"] * count
        parts = [p.strip() for p in m.group(1).split(",") if p.strip()]
        while len(parts) < count:
            parts.append("NONE")
        return parts[:count]

    def prefix(name, long=None):
        if long is not None and name.startswith(long):
            return name[len(long):]
        return name.split("_", 1)[1] if "_" in name else name

    species_rows = []
    for ident, sid in sorted(species_defs.items(), key=lambda kv: (kv[1], kv[0])):
        if ident == "SPECIES_NONE" or ident not in entries:
            continue
        b = entries[ident]
        if ".baseHP" not in b:
            continue
        disp = species_names.get(ident, prefix(ident))
        types = list_field(b, "types", 2)
        abilities = list_field(b, "abilities", 2)
        eggs = list_field(b, "eggGroups", 2)
        gm = re.search(r"\.growthRate\s*=\s*(\w+)", b)
        growth = growth_map.get(gm.group(1), 0) if gm else 0
        gender_m = re.search(r"\.genderRatio\s*=\s*([^,\n}]+)", b)
        gender = 0
        if gender_m:
            gv = gender_m.group(1).strip()
            if gv.startswith("PERCENT_FEMALE"):
                mm = re.search(r"PERCENT_FEMALE\(([\d.]+)\)", gv)
                if mm:
                    gender = int(min(254, int(float(mm.group(1)) * 255 / 100)))
            elif gv == "MON_MALE":
                gender = 0
            elif gv == "MON_FEMALE":
                gender = 254
            elif gv == "MON_GENDERLESS":
                gender = 255
            else:
                try:
                    gender = int(gv, 0)
                except ValueError:
                    gender = 0
        friend_m = re.search(r"\.friendship\s*=\s*([^,\n}]+)", b)
        friendship = 70
        if friend_m:
            fv = friend_m.group(1).strip()
            if fv == "STANDARD_FRIENDSHIP":
                friendship = 70
            else:
                try:
                    friendship = int(fv, 0)
                except ValueError:
                    friendship = 70
        base = [num(b, f, 0) for f in ("baseHP", "baseAttack", "baseDefense", "baseSpAttack", "baseSpDefense", "baseSpeed")]
        ev = [num(b, f, 0) for f in ("evYield_HP", "evYield_Attack", "evYield_Defense",
                                     "evYield_SpAttack", "evYield_SpDefense", "evYield_Speed")]
        species_rows.append({
            "id": sid, "ident": prefix(ident), "display": disp,
            "display_zh": zh.get(disp, ""), "growth": growth,
            "type1": prefix(types[0], "TYPE_"), "type2": prefix(types[1], "TYPE_"),
            "abilities": [prefix(x) for x in abilities],
            "gender": gender, "catch": num(b, "catchRate", 0), "exp": num(b, "expYield", 0),
            "eggs": [prefix(x, "EGG_GROUP_") for x in eggs], "eggCycles": num(b, "eggCycles", 0),
            "friendship": friendship, "base": base, "ev": ev,
        })

    move_rows = []
    bm = read("src/data/battle_moves.h")
    for m in re.finditer(r"\[(MOVE_\w+)\]\s*=\s*\{(.*?)\n    \},", bm, re.S):
        ident = m.group(1)
        if ident == "MOVE_NONE" or ident not in move_defs:
            continue
        b = m.group(2)

        def mv(f, d=0):
            mm = re.search(r"\." + f + r"\s*=\s*([^,\n}]+)", b)
            if not mm:
                return d
            v = mm.group(1).strip()
            try:
                return int(v, 0)
            except ValueError:
                return d

        t = re.search(r"\.type\s*=\s*(\w+)", b)
        mdisp = move_names.get(ident, prefix(ident))
        move_rows.append({
            "id": move_defs[ident], "ident": prefix(ident),
            "display": mdisp, "display_zh": zh.get(mdisp, ""),
            "type": prefix(t.group(1), "TYPE_") if t else "NORMAL",
            "power": mv("power"), "accuracy": mv("accuracy"), "pp": mv("pp"),
        })

    # ---- poke_data.h (bot; ASCII only) ----
    out = []
    out.append("/* auto-generated by tools/gen_poke_data.py from game sources */")
    out.append("#ifndef POKE_DATA_H")
    out.append("#define POKE_DATA_H")
    out.append("typedef struct { const char *ident; const char *display; unsigned short id; unsigned char growth; } PokeSpeciesRow;")
    out.append("static const PokeSpeciesRow gPokeSpecies[] = {")
    for r in species_rows:
        out.append("    {%s, %s, %d, %d}," % (cstr(r["ident"]), cstr(r["display"]), r["id"], r["growth"]))
    out.append("};")
    out.append("#define POKE_SPECIES_COUNT %d" % len(species_rows))
    out.append("typedef struct { const char *ident; unsigned short id; unsigned char pp; } PokeMoveRow;")
    out.append("static const PokeMoveRow gPokeMoves[] = {")
    for r in move_rows:
        out.append("    {%s, %d, %d}," % (cstr(r["ident"]), r["id"], r["pp"]))
    out.append("};")
    out.append("#define POKE_MOVE_COUNT %d" % len(move_rows))
    out.append("#endif")
    (ROOT / "tools/poke_data.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")

    # ---- species tsv (GUI) ----
    lines = ["id\tident\tdisplay\tdisplay_zh\tgrowth\ttype1\ttype2\thp\tatk\tdef\tspa\tspd\tspe\t"
             "ability1\tability2\tgender\tcatch\texp\tegg1\tegg2\teggCycles\tfriendship\t"
             "evHp\tevAtk\tevDef\tevSpA\tevSpD\tevSpe"]
    for r in species_rows:
        b = r["base"]
        e = r["ev"]
        lines.append("\t".join(str(x) for x in [
            r["id"], r["ident"], tsv_clean(r["display"]), tsv_clean(r["display_zh"]), r["growth"],
            r["type1"], r["type2"], b[0], b[1], b[2], b[3], b[4], b[5],
            r["abilities"][0], r["abilities"][1], r["gender"], r["catch"], r["exp"],
            r["eggs"][0], r["eggs"][1], r["eggCycles"], r["friendship"],
            e[0], e[1], e[2], e[3], e[4], e[5]]))
    (ROOT / "tools/poke_species.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")

    # ---- moves tsv ----
    lines = ["id\tident\tdisplay\tdisplay_zh\ttype\tpower\taccuracy\tpp"]
    for r in move_rows:
        lines.append("\t".join(str(x) for x in [
            r["id"], r["ident"], tsv_clean(r["display"]), tsv_clean(r["display_zh"]), r["type"],
            r["power"], r["accuracy"], r["pp"]]))
    (ROOT / "tools/poke_moves.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")

    # ---- items tsv ----
    lines = ["id\tident\tdisplay\tdisplay_zh"]
    seen_items = set()
    for ident, iid in sorted(item_defs.items(), key=lambda kv: (kv[1], kv[0])):
        if iid <= 0 or iid in seen_items or ident not in item_names:
            continue
        seen_items.add(iid)
        disp = item_names[ident]
        if set(disp) <= {"?"}:
            disp = prefix(ident)
        lines.append("\t".join([str(iid), prefix(ident), tsv_clean(disp), tsv_clean(zh.get(disp, ""))]))
    (ROOT / "tools/poke_items.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")

    # ---- abilities tsv ----
    lines = ["id\tident\tdisplay\tdisplay_zh"]
    for ident, aid in sorted(ability_defs.items(), key=lambda kv: (kv[1], kv[0])):
        if ident == "ABILITY_NONE":
            lines.append("0\tNONE\tNONE\t无")
            continue
        adisp = ability_names.get(ident, prefix(ident))
        lines.append("\t".join([str(aid), prefix(ident), tsv_clean(adisp), tsv_clean(zh.get(adisp, ""))]))
    (ROOT / "tools/poke_abilities.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")

    print("species:", len(species_rows), "moves:", len(move_rows), "items:", len(item_defs), "abilities:", len(ability_defs))


if __name__ == "__main__":
    main()
