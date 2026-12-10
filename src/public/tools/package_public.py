"""Package the audited public distribution without any model assets or server configs."""

import argparse
import hashlib
from pathlib import Path
import struct
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
AMXX = "cstrike/addons/amxmodx/"
BINARIES = {
    "sparta_hitboxes_public_amxx_i386.so": "modules/",
    "sparta_hitboxes_public_amxx.dll": "modules/",
    "sparta_hitboxes_public.amxx": "plugins/",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args()
    entries = {AMXX + directory + name: (BUILD / name).read_bytes() for name, directory in BINARIES.items()}
    linux, windows, pawn = entries.values()
    if linux[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<HH", linux, 16) != (3, 3):
        raise ValueError("expected an i386 ELF shared object")
    pe = struct.unpack_from("<I", windows, 60)[0]
    if windows[:2] != b"MZ" or windows[pe:pe + 6] != b"PE\0\0\x4c\x01":
        raise ValueError("expected an x86 Windows DLL")
    if pawn[:4] != b"XXMA":
        raise ValueError("expected compiled AMXX bytecode")
    files = {
        AMXX + "configs/sparta_hitboxes_public.cfg": ROOT / "configs/sparta_hitboxes_public.cfg",
        AMXX + "configs/sparta_hitboxes_public_models.ini": ROOT / "configs/sparta_hitboxes_public_models.ini",
        AMXX + "scripting/sparta_hitboxes_public.sma": ROOT / "scripting/sparta_hitboxes_public.sma",
        AMXX + "scripting/include/sparta_hitboxes_public.inc": ROOT / "include/sparta_hitboxes_public.inc",
        "source/native/public_module.cpp": ROOT / "native/public_module.cpp",
        "README.md": ROOT / "README.md",
        "README_RU.md": ROOT / "README_RU.md",
    }
    for name in ("REVISION", "sha256.cpp", "sha256.h"):
        files["source/vendor/sha256/" + name] = ROOT.parent / "vendor/sha256" / name
    for name in ("approve_model.py", "build_public.py", "goldsrc_retarget.py", "normalize_model.py"):
        files["tools/" + name] = ROOT / "tools" / name
    entries.update((name, path.read_bytes()) for name, path in files.items())
    entries["SHA256SUMS.txt"] = "".join(f"{hashlib.sha256(data).hexdigest()}  {name}\n"
                                     for name, data in sorted(entries.items())).encode()
    args.archive.parent.mkdir(parents=True, exist_ok=True)
    with ZipFile(args.archive, "w", compression=ZIP_DEFLATED) as archive:
        for name, data in sorted(entries.items()):
            info = ZipInfo(name, (2026, 12, 10, 0, 0, 0))
            info.compress_type = ZIP_DEFLATED
            info.external_attr = (0o100755 if name.endswith(".so") else 0o100644) << 16
            archive.writestr(info, data)
    with ZipFile(args.archive) as archive:
        assert archive.testzip() is None
        assert set(archive.namelist()) == set(entries)
        assert all(archive.read(name) == data for name, data in entries.items())
    print(f"{len(entries)} files, archive SHA-256 {hashlib.sha256(args.archive.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
