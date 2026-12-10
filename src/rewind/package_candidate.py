"""Export only smoke-verified engine artifacts, reproducible changes, and QA evidence."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parents[1]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def load(path):
    return json.loads(path.read_text(encoding="utf8"))


def client_evidence(build, engine_sha):
    paths = sorted(build.glob("client-*.json"))
    if not paths:
        return None
    reports = {}
    for path in paths:
        data = load(path)
        fixture = Path(data["fixture"])
        assert data["connected"], path
        if "cases" in data:
            case, = data["cases"]
            assert case["client_finished"] and case["screenshots"], path
            indices = case["indices"]
            events = case["server_events"]
            body = case["body"]
        else:
            assert data["client_finished"] and data["screenshots"], path
            indices = data["indices"]
            events = data["server_events"]
            body = 1
        model_name = indices[0]
        relative = f"cstrike/models/player/{model_name}/{model_name}.mdl"
        client_mdl = digest((fixture / "client" / relative).read_bytes())
        server_mdl = digest((fixture / "server" / relative).read_bytes())
        assert client_mdl == server_mdl, path
        if not data.get("competitor"):
            assert len(set(indices[1:])) == 1, path
        if any(tag in path.stem for tag in ("dev5", "dev4")) or ("empty" in path.stem and data.get("rewind")):
            assert data["engine_sha256"] == engine_sha, path
        shot_ids = {int(n) for line in events for n in re.findall(r"player_fire shot=(\d+)", line)}
        hit_ids = {int(n) for line in events for n in re.findall(r"player_shot .* shot=(\d+)", line)}
        assert len(shot_ids) >= 1 and hit_ids <= shot_ids, path
        entry = {
            "client": data.get("client_distribution", "classic"),
            "client_sha256": data["client_sha256"],
            "server_version": data["server_version"],
            "engine_sha256": data["engine_sha256"],
            "model": model_name,
            "mode": data.get("mode", "stationary"),
            "mdl_sha256": client_mdl,
            "meta": data["meta"],
            "body": body,
            "indices": indices,
            "rewind": data.get("rewind"),
            "competitor": data.get("competitor"),
            "view_offset": data["view_offset"],
            "scene_shift": data.get("scene_shift", 0),
            "network": data.get("network"),
            "shots": len(shot_ids),
            "hits": len(hit_ids),
            "server_events": events,
        }
        if "hitbox_status" in data:
            entry["hitbox_status"] = data["hitbox_status"]
        reports[path.stem.removeprefix("client-")] = entry
    return reports


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--public-package", type=Path)
    parser.add_argument("--build-root", type=Path, default=ROOT / "build/v4")
    parser.add_argument("--version-tag", default="sparta-rewind-dev4")
    parser.add_argument("--readme", type=Path, default=ROOT / "README_DEV4_RU.md")
    parser.add_argument("--rehlds-tree", type=Path, default=ROOT / "build/rehlds-v4")
    args = parser.parse_args()
    build = args.build_root
    windows = (build / "win32/swds.dll").read_bytes()
    linux = (build / "linux-i386/engine_i486.so").read_bytes()
    win = load(build / "verify-rewind-release.json")
    lin = load(build / "verification-rewind-linux.json")
    lin_qa = load(build / "verification-rewind-replay-linux.json")
    qa = load(build / "verify-rewind-qa.json")
    public = load(build / "verify-public.json")
    garey = load(build / "verify-garey.json")
    garey_alpha = load(build / "verify-garey-alpha.json")
    matrix = load(build / "local-model-matrix-final.json")
    ptr = struct.unpack_from("<I", windows, 60)[0]
    assert windows[:2] == b"MZ" and windows[ptr:ptr + 6] == b"PE\0\0\x4c\x01"
    assert linux[:6] == b"\x7fELF\x01\x01" and struct.unpack_from("<HH", linux, 16) == (3, 3)
    assert all(b"sv_sparta_qa_trace\0" not in binary for binary in (windows, linux))
    assert win["engine_sha256"] == digest(windows) and lin["engine_sha256"] == digest(linux)
    assert all(args.version_tag in run["version"] for run in (win, lin, qa, lin_qa))
    assert public["initial_grid"] == win["initial_grid"] == qa["initial_grid"]
    assert qa["on"]["selected"] == qa["on"]["restored"] == 1 and qa["on"]["fraction"] == 0.5
    assert qa["off"] == qa["disabled_again"] and qa["off"]["grid"] == qa["model_changed"]["grid"]
    assert qa["off"] == lin_qa["replay"]["off"] == lin_qa["replay"]["model_changed"]
    assert qa["on"] == lin_qa["replay"]["poses"]["10"]
    assert qa["advanced"] == lin_qa["replay"]["advanced"]
    assert qa["engine_sha256"] == matrix["engine_sha256"]
    assert not matrix["amxx_errors"] and matrix["capacity"]
    approved = [row for row in matrix["rows"].values() if row["state"] == "synchronized"]
    assert approved and all(not row["grid_differences"] and row["advanced"] for row in approved)
    for name, seq in (("run", 4), ("jump", 6), ("reload_carbine", 15), ("crouch_c4", 60)):
        assert qa["poses"][name] == lin_qa["replay"]["poses"][str(seq)]
    matrix.pop("fixture", None)
    matrix.pop("asset_path", None)
    matrix_data = (json.dumps(matrix, ensure_ascii=False, indent=2) + "\n").encode("utf8")
    evidence = {
        "windows": win, "linux": lin, "synthetic_rewind_windows": qa, "synthetic_rewind_linux": lin_qa,
        "model_selection_a_b": {"sparta_public": public, "garey_3_0_1": garey, "garey_github_2_0_3": garey_alpha},
        "live_player_tested": False, "deployed_to_production": False,
        "goldclient_rerun": False,
    }
    bench_path = build / "bench-dev5-vs-dev4.json"
    if bench_path.is_file():
        evidence["local_cpu_benchmark"] = load(bench_path)
    wide_path = build / "wide-matrix.json"
    if wide_path.is_file():
        wide = load(wide_path)
        wide.pop("fixture", None)
        wide.pop("asset_path", None)
        evidence["wide_mdl_qa"] = wide
    client = client_evidence(build, win["engine_sha256"])
    if client is not None:
        evidence["goldclient_rerun"] = True
        evidence["local_goldclient_comparison"] = client
    files = {
        "README_RU.md": args.readme.read_bytes(),
        "VERIFICATION_RU.md": (build / "VERIFICATION_RU.md").read_bytes(),
        "test-engine/windows-x86/swds.dll": windows,
        "test-engine/linux-i386/engine_i486.so": linux,
        "source/SPARTA-ReHLDS-Rewind-Candidate.patch": (build / "SPARTA-ReHLDS-Rewind-Candidate.patch").read_bytes(),
        "source/REHLDS-LICENSE.txt": (args.rehlds_tree / "LICENSE").read_bytes(),
        "qa/evidence.json": (json.dumps(evidence, ensure_ascii=False, indent=2) + "\n").encode("utf8"),
        "qa/local-model-matrix.json": matrix_data,
    }
    if args.public_package:
        public_zip = args.public_package.read_bytes()
        assert digest(public_zip) == "e4726da16dc5e058c2530b1a4f7c7cc581b4476a4aba767475facabd2b6a0db2"
        files["SPARTA_Hitboxes_Public_1.1.0.zip"] = public_zip
    for name in ("apply_rehlds.py", "build_linux.py", "build_win.py", "verify_next.py", "package_candidate.py",
                 "sparta_pose.h", "studio_pose.inl", "unlag_pose.inl", "world_pose.inl", "qa_pose.inl", "pose_test.cpp"):
        files["source/rewind/" + name] = (ROOT / "rewind" / name).read_bytes()
    for name in ("test_client_strafe.py", "strafe_qa.sma", "bench_dev5.py"):
        localqa_file = ROOT / "localqa" / name
        if localqa_file.is_file():
            files["source/localqa/" + name] = localqa_file.read_bytes()
    screenshots_dir = build / "screenshots"
    if screenshots_dir.is_dir():
        for png in sorted(screenshots_dir.glob("*.png")):
            files["qa/screenshots/" + png.name] = png.read_bytes()
    files["SHA256SUMS.txt"] = "".join(f"{digest(data)}  {name}\n" for name, data in sorted(files.items())).encode("ascii")
    args.destination.parent.mkdir(parents=True, exist_ok=True)
    with ZipFile(args.destination, "w", compression=ZIP_DEFLATED) as archive:
        for name, data in sorted(files.items()):
            archive.writestr(name, data)
    with ZipFile(args.destination) as archive:
        assert archive.testzip() is None and archive.namelist() == sorted(files)
        assert all(archive.read(name) == data for name, data in files.items())
    print(f"{len(files)} verified entries; ZIP SHA-256 {digest(args.destination.read_bytes())}")


if __name__ == "__main__":
    main()
