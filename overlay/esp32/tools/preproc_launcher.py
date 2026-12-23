#!/usr/bin/env python3
"""ESP32 preproc launcher.

CMake invokes this as a compiler launcher for the main component:

    python preproc_launcher.py <project_root> <compiler> <compiler args...>

For game sources under ``src/`` it runs the pipeline the PC/GBA builds use:

    xtensa-gcc -E  ->  tools/preproc (charmap.txt)  ->  xtensa-gcc -c

so `_()` strings and `INCBIN_*` assets become real game data. Everything else
(platform backends, data objects) is compiled unchanged.
"""

import os
import pathlib
import shlex
import subprocess
import sys


def find_mingw_bin(root):
    """Locate the 32-bit MSYS2 runtime directory used by preproc.exe.

    prepare.ps1 records its -Msys2Root in pc_build/.msys2_root, so an ESP-IDF
    build does not depend on a hard-coded C:\msys64 path. POKE_MINGW_BIN and
    MSYS2_ROOT are still honoured for manual setups.
    """
    env_bin = os.environ.get("POKE_MINGW_BIN")
    if env_bin:
        return env_bin

    state = root / "pc_build" / ".msys2_root"
    try:
        msys_root = state.read_text(encoding="utf-8").strip()
    except OSError:
        msys_root = ""
    if not msys_root:
        msys_root = os.environ.get("MSYS2_ROOT", "")
    if msys_root:
        candidate = pathlib.Path(msys_root) / "mingw32" / "bin"
        if candidate.is_dir():
            return str(candidate)
    return r"C:\msys64\mingw32\bin"


def expand_response_files(args):
    """Expand @file arguments (ccache/ninja response files)."""
    expanded = []
    for arg in args:
        if arg.startswith("@") and os.path.isfile(arg[1:]):
            with open(arg[1:], "r", encoding="utf-8", errors="replace") as handle:
                expanded.extend(shlex.split(handle.read(), posix=False))
        else:
            expanded.append(arg)
    return expanded


def split_args(args):
    src = None
    out = None
    flags = []
    i = 0
    n = len(args)
    while i < n:
        arg = args[i]
        if arg == "-o" and i + 1 < n:
            out = args[i + 1]
            i += 2
            continue
        if arg == "-c":
            i += 1
            continue
        if not arg.startswith("-") and arg.lower().endswith((".c", ".cc", ".cpp")):
            src = arg
            i += 1
            continue
        flags.append(arg)
        i += 1
    return src, out, flags


def strip_dependency_flags(flags):
    out = []
    i = 0
    n = len(flags)
    while i < n:
        arg = flags[i]
        if arg in ("-MD", "-MMD"):
            i += 1
            continue
        if arg in ("-MT", "-MF", "-MQ") and i + 1 < n:
            i += 2
            continue
        if arg.startswith(("-MT", "-MF", "-MQ")):
            i += 1
            continue
        out.append(arg)
        i += 1
    return out


def is_game_source(root, path):
    try:
        resolved = pathlib.Path(path).resolve()
    except OSError:
        return False
    if resolved.suffix != ".c":
        return False
    return (root / "src") in resolved.parents


def main():
    if len(sys.argv) < 3:
        sys.stderr.write("usage: preproc_launcher.py <root> <compiler> <args...>\n")
        return 2

    root = pathlib.Path(sys.argv[1]).resolve()
    args = expand_response_files(sys.argv[2:])
    compiler, args = args[0], args[1:]
    src, out, flags = split_args(args)

    if src is None or out is None or not is_game_source(root, src):
        return subprocess.call([compiler] + args)

    i_path = pathlib.Path(out + ".preproc.i").resolve()
    c_path = pathlib.Path(out + ".preproc.c").resolve()

    cpp = subprocess.run(
        [compiler] + strip_dependency_flags(flags) + ["-E", src, "-o", str(i_path)],
        capture_output=True,
    )
    if cpp.returncode != 0:
        sys.stderr.buffer.write(cpp.stderr)
        return cpp.returncode

    env = os.environ.copy()
    mingw_bin = find_mingw_bin(root)
    if os.path.isdir(mingw_bin):
        env["Path"] = mingw_bin + os.pathsep + env.get("Path", "")

    preproc = root / "pc_build" / "tools" / "preproc" / "preproc.exe"
    converted = subprocess.run(
        [str(preproc), str(i_path), "charmap.txt"],
        cwd=str(root / "pc_build"),
        capture_output=True,
        env=env,
    )
    if converted.returncode != 0:
        sys.stderr.write(
            "preproc failed on %s (exit %d)\n" % (src, converted.returncode)
        )
        sys.stderr.buffer.write(converted.stderr)
        return converted.returncode

    c_path.write_bytes(converted.stdout)
    return subprocess.call([compiler] + flags + ["-c", str(c_path), "-o", out])


if __name__ == "__main__":
    sys.exit(main())
