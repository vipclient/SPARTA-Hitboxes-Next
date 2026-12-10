"""Cross-build the isolated Linux i386 ReHLDS candidate using Zig."""

import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess

from apply_rehlds import REVISION


def pt_load_gaps(so_path):
    raw = so_path.read_bytes()
    e_phoff = struct.unpack_from("<I", raw, 28)[0]
    e_phentsize, e_phnum = struct.unpack_from("<HH", raw, 42)
    gaps = []
    prev_end = None
    for i in range(e_phnum):
        p_type, _, p_vaddr, _, _, p_memsz, _, _ = struct.unpack_from("<8I", raw, e_phoff + i * e_phentsize)
        if p_type == 1:
            pg_start = p_vaddr & ~0xFFF
            pg_end = (p_vaddr + p_memsz + 0xFFF) & ~0xFFF
            if prev_end is not None and pg_start > prev_end:
                gaps.append((i, prev_end, pg_start))
            prev_end = pg_end
    return gaps


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--zig", default=shutil.which("zig") or str(Path(os.environ.get("LOCALAPPDATA", ".")) /
                        "Programs/SPARTA-Recovery/zig-x86_64-windows-0.15.2/zig.exe"))
    parser.add_argument("--compile-only", action="store_true")
    parser.add_argument("--qa", action="store_true")
    parser.add_argument("--marker", choices=("dev7.1-unified",), default="dev7.1-unified")
    args = parser.parse_args()
    tree, out = args.source.resolve(), args.output.resolve()
    assert subprocess.check_output(["git", "-C", tree, "rev-parse", "HEAD"], text=True).strip() == REVISION
    root = tree / "rehlds"
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf8")
    files = []
    for key in ("ENGINE_SRCS", "COMMON_SRCS", "PUBLIC_SRCS"):
        section = re.search(r"^set\(" + key + r"\s*(.*?)\n\)", cmake, re.S | re.M)[1]
        files.extend(root / token.strip('"') for token in section.split())
    if args.compile_only:
        files = [path for path in files if path.name in {"sv_main.cpp", "sv_user.cpp", "r_studio.cpp", "pmovetst.cpp", "world.cpp"}]
    else:
        files.extend(path for path in (tree / "dep/bzip2/src").glob("*.c") if path.name != "precompiled.c")
    version = root / "version/appversion.h"
    banner = (f'#pragma once\n#define APP_VERSION "3.15.0.0-sparta-rewind-{args.marker}"\n'
        f'#define APP_COMMIT_SHA "{REVISION[:7]}"\n#define APP_COMMIT_DATE "Sep 20 2026"\n'
        '#define APP_COMMIT_TIME "21:56:29"\n'
        '#define APP_COMMIT_URL "https://github.com/rehlds/ReHLDS/commit/"\n')
    if not version.is_file() or version.read_text(encoding="ascii") != banner:
        version.write_text(banner, encoding="ascii")
    out.mkdir(parents=True, exist_ok=True)
    triple = "x86-linux-gnu.2.17"
    include = [root / sub for sub in ("", "common", "engine", "pm_shared", "rehlds", "testsuite", "public", "public/rehlds")]
    include += [tree / "dep/bzip2/include", tree / "dep/cppunitlite/include"]
    definitions = ("SWDS REHLDS_JIT REHLDS_SSE REHLDS_FIXES REHLDS_CHECKS REHLDS_API REHLDS_SELF REHLDS_OPT_PEDANTIC "
                   "HAVE_OPT_STRTOOLS USE_BREAKPAD_HANDLER _LINUX LINUX _stricmp=strcasecmp _strnicmp=strncasecmp "
                   "_strdup=strdup _unlink=unlink _vsnprintf=vsnprintf _vsnwprintf=vswprintf").split()
    if args.qa:
        definitions.append("SPARTA_REWIND_QA")
    common = ["-target", triple, "-O2", "-msse3", "-fPIC", "-fno-strict-aliasing", "-fno-strict-overflow",
              "-ffunction-sections", "-fdata-sections", "-Wno-everything",
              *["-D" + key for key in definitions], *["-I" + str(path) for path in include]]

    def unit(path):
        obj = out / (re.sub(r"[^a-zA-Z0-9]", "_", path.relative_to(tree).as_posix()) + ".o")
        c = path.suffix == ".c"
        language = ["cc", "-std=gnu11"] if c else ["c++", "-std=gnu++17", "-fno-rtti", "-fno-exceptions"]
        crc = ["-mcrc32"] if path == root / "engine/public_amalgamation.cpp" else []
        result = subprocess.run([args.zig, *language, *common, *crc, "-c", path, "-o", obj],
                                cwd=out, capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError(f"{path.name}\n{result.stdout}{result.stderr}")
        return obj

    with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
        objects = list(pool.map(unit, files))
    if not args.compile_only:
        lib = root / "lib/linux32"
        target_so = out / "engine_i486.so"

        def link(extra_objs=()):
            subprocess.run([args.zig, "c++", "-target", triple, "-shared", "-Wl,--gc-sections", "-Wl,-z,notext",
                            "-Wl,--no-undefined", "-Wl,--version-script=" + str(tree / "version_script.lds"),
                            "-Wl,-rpath,$ORIGIN/.", *objects, *extra_objs, lib / "libaelf32.a",
                            lib / "libsteam_api.so", "-ldl", "-lrt", "-lm", "-o", target_so], cwd=out, check=True)

        link()
        # LLD's --rosegment can leave an unmapped 4 KB page hole between PT_LOAD[R] and PT_LOAD[RX]
        # if .rodata ends within 15 bytes of a page boundary, which crashes AMX Mod X's linear scanner.
        gaps = pt_load_gaps(target_so)
        if gaps:
            pad_c = out / "_sparta_elf_guard.c"
            pad_o = out / "_sparta_elf_guard.o"
            pad_c.write_text('__attribute__((used, retain, aligned(16), section(".rodata"))) '
                             'const char sparta_elf_rodata_guard[64] = "SPARTA_ELF_CONTIGUOUS_PT_LOAD_GUARD";\n',
                             encoding="ascii")
            subprocess.run([args.zig, "cc", "-target", triple, "-O2", "-fPIC", "-c", pad_c, "-o", pad_o],
                           cwd=out, check=True)
            link([pad_o])
            gaps = pt_load_gaps(target_so)
        if gaps:
            raise RuntimeError(f"Unmapped PT_LOAD page gap in {target_so}: {gaps}")
    print(f"Compiled {len(objects)} Linux i386 translation units")


if __name__ == "__main__":
    main()
