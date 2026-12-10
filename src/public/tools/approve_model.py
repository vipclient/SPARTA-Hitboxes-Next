"""Print a SHA-256 approval row for a verified CS 1.6 player model bundle."""

import argparse
import hashlib
from pathlib import Path
import re
import struct
import sys


NAME = re.compile(r"[a-zA-Z0-9_-]{1,62}\Z")
GROUP = re.compile(r"models/(?:[a-zA-Z0-9_-]+/)*[a-zA-Z0-9_-]+\.mdl\Z")
MAX_FILE = 64 * 1024 * 1024


def first_visible_body(data):
    """Return the lowest body value with geometry, or None if the table is not usable."""
    if len(data) < 244:
        return None
    count, table = struct.unpack_from("<II", data, 204)
    if not 1 <= count <= 32 or not 244 <= table <= len(data) - count * 76:
        return None
    result = None
    for i in range(count):
        variants, base, start = struct.unpack_from("<III", data, table + i * 76 + 64)
        if not 1 <= variants <= 64 or not base or not 244 <= start <= len(data) - variants * 112:
            return None
        for j in range(variants):
            offset = start + j * 112
            meshes = struct.unpack_from("<I", data, offset + 72)[0]
            vertices = struct.unpack_from("<I", data, offset + 80)[0]
            body = base * j
            if meshes and vertices and body <= 2**31 - 1 and (result is None or body < result):
                result = body
    return result


def has_head_and_torso(data):
    count, table = struct.unpack_from("<II", data, 156)
    if not 1 <= count <= 128 or not 244 <= table <= len(data) - count * 32:
        return False
    groups = {struct.unpack_from("<I", data, table + i * 32 + 4)[0] for i in range(count)}
    return 1 in groups and bool(groups & {2, 3})


def read_asset(path, magic):
    if not 76 <= path.stat().st_size <= MAX_FILE:
        raise ValueError(f"unexpected length for {path.name}")
    data = path.read_bytes()
    if data[:8] != magic + b"\x0a\0\0\0" or struct.unpack_from("<I", data, 72)[0] != len(data):
        raise ValueError(f"expected a complete GoldSrc v10 {magic.decode()} in {path.name}")
    return data


def bundle_sha256(game, name):
    if not NAME.fullmatch(name):
        raise ValueError("model directory and file stem must be a simple CS model name")
    data = read_asset(game / "models/player" / name / f"{name}.mdl", b"IDST")
    if len(data) < 244:
        raise ValueError("truncated Studio header")
    sequences, _, count, groups = struct.unpack_from("<4I", data, 164)
    if sequences < 111 or not 1 <= count <= 32 or not 244 <= groups <= len(data) - count * 104:
        raise ValueError("expected a standard CS 1.6 player animation set and a valid group table")
    hash_value = hashlib.sha256(data)
    for i in range(1, count):
        start = groups + i * 104 + 32
        raw = data[start:start + 64]
        if b"\0" not in raw:
            raise ValueError(f"unterminated pathname in sequence group {i}")
        relative = raw.split(b"\0", 1)[0].decode("ascii")
        if not GROUP.fullmatch(relative):
            raise ValueError(f"invalid pathname in sequence group {i}")
        hash_value.update(read_asset(game / relative, b"IDSQ"))
    return hash_value.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", required=True, type=Path)
    parser.add_argument("model", nargs="+")
    args = parser.parse_args()
    try:
        for name in args.model:
            digest = bundle_sha256(args.game, name)
            path = args.game / "models/player" / name / f"{name}.mdl"
            data = read_asset(path, b"IDST")
            body = first_visible_body(data)
            if body is None:
                print(f"Warning: {name}: could not confirm a visible bodygroup. Verify it in game before approval.", file=sys.stderr)
            elif body:
                print(f"Warning: {name}: body 0 has no mesh. Set a verified visible body (first candidate: {body}) in your skin plugin.",
                      file=sys.stderr)
            if not has_head_and_torso(data):
                print(f"Warning: {name}: missing a head and/or torso hitgroup. The public module will reject this model.",
                      file=sys.stderr)
            print(f"{name} {digest}")
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
