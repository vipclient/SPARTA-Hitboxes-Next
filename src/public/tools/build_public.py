"""Rebuild the SPARTA Hitboxes Public Pawn plugin and one native target."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess


def main():
    root = Path(__file__).resolve().parents[1]
    source = root / "source" if (root / "source").is_dir() else root
    pawn = root / "cstrike/addons/amxmodx/scripting"
    if not pawn.is_dir():
        pawn = root / "scripting"
    vendor = source / "vendor/sha256"
    if not vendor.is_dir():
        vendor = root.parent / "vendor/sha256"
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=("windows", "linux"), required=True)
    parser.add_argument("--amxxpc", required=True, type=Path)
    parser.add_argument("--include", required=True, type=Path, help="AMXX include directory with ReAPI includes")
    parser.add_argument("--out", default=root / "build", type=Path)
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    cpp = [str(source / "native/public_module.cpp"), str(vendor / "sha256.cpp")]
    if args.target == "linux":
        tool = shutil.which("zig")
        if not tool:
            parser.error("Zig must be on PATH")
        native = [tool, "c++", "-target", "x86-linux-gnu.2.17", "-shared", "-O2", "-std=c++17", "-fPIC",
                  "-fvisibility=hidden", "-Wall", "-Wextra", "-Werror", "-Wl,--no-undefined", "-Wl,--strip-all",
                  "-I" + str(vendor), *cpp, "-o", str(out / "sparta_hitboxes_public_amxx_i386.so")]
    else:
        cl = shutil.which("cl.exe")
        if not cl or not os.environ.get("INCLUDE") or not os.environ.get("LIB"):
            parser.error("run from an x86 MSVC developer prompt")
        native = [cl, "/nologo", "/LD", "/std:c++17", "/O2", "/MT", "/EHsc", "/utf-8", "/W4", "/WX",
                  "/FIintrin.h", "/I" + str(vendor), *cpp, "/link", "/MACHINE:X86", "/NOIMPLIB",
                  "/OUT:" + str(out / "sparta_hitboxes_public_amxx.dll")]
    subprocess.run(native, cwd=out, check=True)
    compiler = args.amxxpc.resolve()
    public_inc = pawn / "include" if (pawn / "include").is_dir() else root / "include"
    subprocess.run([str(compiler), str(pawn / "sparta_hitboxes_public.sma"), "-i" + str(public_inc),
                    "-i" + str(args.include.resolve()), "-o" + str(out / "sparta_hitboxes_public.amxx")],
                   cwd=compiler.parent, check=True)


if __name__ == "__main__":
    main()
