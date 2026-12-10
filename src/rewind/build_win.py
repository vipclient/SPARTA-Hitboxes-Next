"""Build the isolated x86 Windows ReHLDS candidate using the upstream project source list."""

import argparse
import concurrent.futures
from pathlib import Path
import re
import shutil
import subprocess
import xml.etree.ElementTree as ET

from apply_rehlds import REVISION


def environment():
    from os import environ
    if environ.get("VSCMD_ARG_TGT_ARCH") == "x86" and shutil.which("cl.exe"):
        return environ.copy()
    raise SystemExit("Run from an x86 Developer Command Prompt for Visual Studio.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--compile-only", action="store_true")
    parser.add_argument("--qa", action="store_true", help="Build with the isolated replay test command")
    parser.add_argument("--marker", choices=("dev7.1-unified",), default="dev7.1-unified")
    args = parser.parse_args()
    tree, out = args.source.resolve(), args.output.resolve()
    assert subprocess.check_output(["git", "-C", tree, "rev-parse", "HEAD"], text=True).strip() == REVISION
    root = tree / "rehlds"
    project = root / "msvc/ReHLDS.vcxproj"
    ns = {"m": "http://schemas.microsoft.com/developer/msbuild/2003"}
    xml = ET.parse(project)
    config = "=='Release|Win32'"
    definitions = next(rule.find("m:ClCompile/m:PreprocessorDefinitions", ns).text.split(";")[:-1]
                       for rule in xml.findall("m:ItemDefinitionGroup", ns) if config in rule.get("Condition", ""))
    if args.qa:
        definitions.append("SPARTA_REWIND_QA")
    files = []
    for node in xml.findall("m:ItemGroup/m:ClCompile", ns):
        if not any(config in rule.get("Condition", "") and rule.text == "true"
                   for rule in node.findall("m:ExcludedFromBuild", ns)):
            files.append((project.parent / node.attrib["Include"]).resolve())
    if args.compile_only:
        files = [file for file in files if file.name in {"sv_main.cpp", "sv_user.cpp", "r_studio.cpp", "pmovetst.cpp", "world.cpp"}]
    else:
        files.extend(path for path in (tree / "dep/bzip2/src").glob("*.c") if path.name != "precompiled.c")

    version = root / "version/appversion.h"
    banner = (f'#pragma once\n#define APP_VERSION "3.15.0.0-sparta-rewind-{args.marker}"\n'
                       f'#define APP_COMMIT_SHA "{REVISION[:7]}"\n'
                       '#define APP_COMMIT_DATE "Sep 20 2026"\n#define APP_COMMIT_TIME "21:56:29"\n'
                       '#define APP_COMMIT_URL "https://github.com/rehlds/ReHLDS/commit/"\n')
    if not version.is_file() or version.read_text(encoding="ascii") != banner:
        version.write_text(banner, encoding="ascii")
    out.mkdir(parents=True, exist_ok=True)
    env = environment()
    cl, link = (shutil.which(name, path=env["PATH"]) for name in ("cl.exe", "link.exe"))
    include = [root / sub for sub in ("", "metamod/include", "public/rehlds", "common", "engine", "public", "pm_shared", "rehlds", "testsuite")]
    include += [tree / "dep/bzip2/include", tree / "dep/cppunitlite/include"]
    common = [cl, "/nologo", "/c", "/O2", "/Gy", "/MT", "/std:c++17", "/arch:IA32", "/W3", "/source-charset:windows-1251",
              *["/D" + token for token in definitions + ["WIN32", "NDEBUG", "_WINSOCK_DEPRECATED_NO_WARNINGS"]],
              *["/I" + str(path) for path in include]]

    def unit(path):
        obj = out / (re.sub(r"[^a-zA-Z0-9]", "_", path.relative_to(tree).as_posix()) + ".obj")
        result = subprocess.run([*common, path, "/Fo" + str(obj)], cwd=out, env=env, capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)
        return obj, result.stdout + result.stderr

    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        outputs = list(pool.map(unit, files))
    (out / "compile.log").write_text("".join(log for _, log in outputs), encoding="utf8")
    if not args.compile_only:
        libs = [str(root / "lib" / lib) for lib in ("steam_api.lib", "libacof32.lib")]
        subprocess.run([link, "/NOLOGO", "/DLL", "/MACHINE:X86", "/OPT:REF", "/OPT:ICF", "/BASE:0x4970000",
                        "/OUT:" + str(out / "swds.dll"), *[str(obj) for obj, _ in outputs], *libs,
                        "psapi.lib", "ws2_32.lib", "winmm.lib", "advapi32.lib", "user32.lib"], cwd=out, env=env, check=True)
    print(f"Compiled {len(outputs)} Windows x86 translation units")


if __name__ == "__main__":
    main()
