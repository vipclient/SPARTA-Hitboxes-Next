"""Run a pinned Win32 replay, plus a same-map model-selection comparison with Garey27."""

import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import time
from zipfile import ZipFile


ROOT = Path(__file__).resolve().parents[1]
PUBLIC = ROOT.parent / "public"
sys.path.insert(0, str(PUBLIC / "qa"))
from verify_public import DEFAULT_DONOR, fixture, info, make_assets, rcon, verify, write

BUILD = Path(os.environ.get("SPARTA_REWIND_BUILD_ROOT", ROOT / "build")).resolve()
FIXER = ROOT.parent / "build/hitbox_fixer-3.0.1.zip"
ALPHA_SHA = "ef0f2bd7170e3a52fc6425dc08f03de3ec109b58b4e5587c75fa3a5ea180d78d"


def result(text):
    match = re.search(r"selected=(\d+) fraction=(-?\d+\.\d+) shift=(-?\d+\.\d+) restored=(\d+) grid=([0-8-]+)", text)
    assert match and len(match[5]) == 65, text
    sample = {"selected": int(match[1]), "fraction": float(match[2]), "shift": float(match[3]),
              "restored": int(match[4]), "grid": match[5]}
    stats = re.search(r"transition=(-?\d+\.\d+) builds=(\d+) hull=(-?\d+) physical=(\d+) rejects=(\d+)", text)
    if stats:
        sample.update(transition=float(stats[1]), builds=int(stats[2]), hull=int(stats[3]),
                      physical=int(stats[4]), rejects=int(stats[5]))
    extra = re.search(r"radius=(-?\d+\.\d+) hullhit=(-?\d+) farbuilds=(\d+)", text)
    if extra:
        sample.update(radius=float(extra[1]), hullhit=int(extra[2]), farbuilds=int(extra[3]))
    perf = re.search(r"planehits=(\d+) activebones=(-?\d+)", text)
    if perf:
        sample.update(planehits=int(perf[1]), activebones=int(perf[2]))
    return sample


def advanced_cases(call, baseline):
    cases = {}
    for name, seq, scenario, weight, hull in (
        ("transition", 10, 1, 0.75, 0), ("gap", 10, 2, 0.0, 0), ("foreign_model", 10, 3, 0.0, 0),
        ("duck", 60, 4, 0.0, 1), ("enter_duck", 60, 5, 0.0, 0), ("foreign_hull", 10, 6, 0.0, 0),
    ):
        sample = call(seq, 0, scenario)
        assert sample["selected"] == sample["restored"] == sample["physical"] == sample["builds"] == 1, sample
        assert sample["transition"] == weight and sample["hull"] == hull and sample["shift"] == -24.0, sample
        cases[name] = sample
    assert cases["transition"]["grid"] != baseline["grid"], cases
    assert all(cases[name]["grid"] == baseline["grid"] for name in ("gap", "foreign_model", "foreign_hull")), cases
    assert sum(sample["rejects"] for sample in cases.values()) > 0, cases
    if "radius" in baseline:
        assert 50.0 < baseline["radius"] < 400.0, baseline
        strafe = call(10, 0, 7)
        assert strafe["selected"] == strafe["restored"] == strafe["physical"] == strafe["builds"] == 1, strafe
        assert strafe["grid"] != baseline["grid"], (strafe, baseline)
        gait = call(10, 0, 8)
        assert gait["selected"] == gait["restored"] == gait["physical"] == gait["builds"] == 1, gait
        assert gait["shift"] == -90.0 and gait["grid"] != baseline["grid"], (gait, baseline)
        single = call(10, 0, 9)
        assert single["selected"] == single["restored"] == single["physical"] == single["builds"] == 1, single
        assert single["fraction"] == 0.0 and single["shift"] == -32.0, single
        knife = call(60, 0, 10)
        assert knife["selected"] == knife["restored"] == knife["physical"] == knife["builds"] == 1, knife
        assert knife["hull"] == 1 and knife["hullhit"] == 0, knife
        ladder = call(10, 0, 11)
        assert ladder["selected"] == ladder["restored"] == ladder["physical"] == ladder["builds"] == 1, ladder
        assert ladder["farbuilds"] == 0 and 50.0 < ladder["radius"] < 400.0, ladder
        cases.update(strafe_yaw=strafe, gait_stride=gait, single_packet=single,
                     knife_crouch_hull=knife, ladder_and_coarse=ladder)
        if "planehits" in baseline:
            assert baseline["planehits"] >= 50 and 1 <= baseline["activebones"] <= 32, baseline
            gait_frame = call(15, 0, 12)
            assert gait_frame["selected"] == gait_frame["restored"] == gait_frame["physical"] == gait_frame["builds"] == 1, gait_frame
            assert gait_frame["planehits"] >= 50 and 1 <= gait_frame["activebones"] <= 32, gait_frame
            cases["gait_change_frame"] = gait_frame
    return cases


def run(name, port, engine=None):
    directory = Path(tempfile.mkdtemp(prefix=f"qa-{name}-", dir=BUILD))
    pwd = secrets.token_hex(12)
    fixture(DEFAULT_DONOR, directory, "fixer" if name == "garey" else "stock", pwd, FIXER)
    if engine is not None:
        # The existing .dll is a hardlink into the donor. Replace the scratch entry, never its contents.
        destination = directory / "swds.dll"
        destination.unlink()
        shutil.copyfile(engine, destination)
    game = directory / "cstrike"
    if name == "garey-alpha":
        alpha = BUILD / "hitbox_fix-bin-2.0.3.zip"
        assert hashlib.sha256(alpha.read_bytes()).hexdigest() == ALPHA_SHA
        with ZipFile(alpha) as archive:
            for path in ("addons/hitboxfixer/hitbox_fix_mm.dll", "addons/hitboxfixer/hbf.cfg"):
                write(game / path, archive.read(path))
        cfg = game / "addons/metamod/plugins.ini"
        write(cfg, "win32 addons/hitboxfixer/hitbox_fix_mm.dll\n" + cfg.read_text(encoding="utf8"))
    amxx = game / "addons/amxmodx"
    assets = make_assets(game, game)
    for binary in ("third_party_models.amxx", "sparta_hitboxes_public.amxx"):
        shutil.copyfile(PUBLIC / "build" / binary, amxx / "plugins" / binary)
    shutil.copyfile(PUBLIC / "build/sparta_hitboxes_public_amxx.dll", amxx / "modules/sparta_hitboxes_public_amxx.dll")
    public = name not in ("garey", "garey-alpha")
    write(amxx / "configs/plugins.ini", ("sparta_hitboxes_public.amxx\n" if public else "") + "third_party_models.amxx\n")
    write(amxx / "configs/modules.ini", "reapi\n" + ("sparta_hitboxes_public\n" if public else ""))
    write(amxx / "configs/sparta_hitboxes_public.cfg", "sparta_hbp_mode 2\n")
    write(amxx / "configs/sparta_hitboxes_public_models.ini", "".join(f"{model} {sha}\n" for _, model, sha in assets))
    hidden = subprocess.STARTUPINFO()
    hidden.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    hidden.wShowWindow = 0
    call = lambda command: rcon(port, pwd, command)
    proc = subprocess.Popen([str(directory / "hlds.exe"), "-console", "-nomaster", "-insecure", "-game", "cstrike",
                             "-port", str(port), "+ip", "127.0.0.1", "+maxplayers", "32", "+map", "de_dust2",
                             "-condebug"], cwd=directory, startupinfo=hidden, creationflags=subprocess.CREATE_NEW_CONSOLE)
    try:
        for _ in range(44):
            if proc.poll() is not None:
                raise RuntimeError(f"HLDS exited: {directory}")
            try:
                listing = call("amxx plugins")
                if f"{2 if public else 1} plugins, {2 if public else 1} running" in listing or (not public and "1 plugin, 1 running" in listing):
                    break
            except (OSError, ValueError):
                pass
            time.sleep(0.25)
        else:
            raise RuntimeError(f"HLDS did not become ready: {directory}")
        report = {"version": call("version"), "plugins": listing, "meta": call("meta list")}
        call("hbp_qa_spawn")
        time.sleep(1.2)
        report["roles"] = call("hbp_qa_probe")
        report["initial_grid"] = call("hbp_qa_trace")
        verify(report["roles"], [1, 2, 1] if public else [0, 0, 1])
        if not public:
            if name == "garey-alpha":
                assert re.search(r"HitBox Fix\s+RUN\b.*v2\.0\.3\b", report["meta"]), report
                report["archive_sha256"] = ALPHA_SHA
            else:
                assert re.search(r"Hitbox Fixer\s+RUN\b.*v3\.0\.1\b", report["meta"]), report
            return report
        if engine is not None:
            assert "sparta-rewind-dev" in report["version"], report["version"]
            deployed = (directory / "swds.dll").read_bytes()
            assert deployed == engine.read_bytes()
            report["engine_sha256"] = hashlib.sha256(deployed).hexdigest()
            report["default"] = call("sv_sparta_hitbox_rewind")
            assert re.search(r'sv_sparta_hitbox_rewind[" ]+is[ "\t]+0', report["default"]), report["default"]
            report["hitbox_status"] = call("sv_sparta_hitbox_status")
            assert "[SPARTA Hitboxes Next]" in report["hitbox_status"], report["hitbox_status"]
            if name == "rewind-release":
                assert b"sv_sparta_qa_trace\0" not in engine.read_bytes(), "QA command is present in the regular DLL"
        if name == "rewind-qa":
            _, slots = info(report["roles"])
            query = f"sv_sparta_qa_trace {slots[1][1]} {slots[0][1]} 10 "
            report["off"] = result(call(query + "0"))
            report["off_knife_hull"] = result(call(f"sv_sparta_qa_trace {slots[1][1]} {slots[0][1]} 60 0 10"))
            if "hullhit" in report["off_knife_hull"]:
                assert report["off_knife_hull"]["hullhit"] == 1, report["off_knife_hull"]
            call("sv_sparta_hitbox_rewind 1")
            report["on"] = result(call(query + "0"))
            report["model_changed"] = result(call(query + "1"))
            if "builds" in report["on"]:
                def replay(seq, changed, scenario):
                    return result(call(f"sv_sparta_qa_trace {slots[1][1]} {slots[0][1]} {seq} {changed} {scenario}"))
                report["advanced"] = advanced_cases(replay, report["on"])
                assert report["on"]["builds"] == 1 and report["off"]["builds"] == report["model_changed"]["builds"] == 0
            report["poses"] = {}
            for label, sequence in (("run", 4), ("jump", 6), ("reload_carbine", 15), ("crouch_c4", 60)):
                sample = result(call(f"sv_sparta_qa_trace {slots[1][1]} {slots[0][1]} {sequence} 0"))
                assert sample["selected"] == sample["restored"] == 1 and sample["fraction"] == 0.5, sample
                report["poses"][label] = sample
            call("sv_sparta_hitbox_rewind 0")
            report["disabled_again"] = result(call(query + "0"))
            before, after, changed = (report[k] for k in ("off", "on", "model_changed"))
            assert after["selected"] == 1 and after["fraction"] == 0.5, report
            assert before["selected"] == changed["selected"] == 0, report
            assert all(r["restored"] == 1 and r["shift"] == -24.0 for r in (before, after, changed)), report
            assert before["grid"] != after["grid"] and before["grid"] == changed["grid"], report
            assert before == report["disabled_again"], report
            assert len({r["grid"] for r in report["poses"].values()}) >= 3, report["poses"]
        return report
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=8)


def main():
    BUILD.mkdir(parents=True, exist_ok=True)
    targets = [("public", 28660, None), ("garey", 28661, None), ("rewind-release", 28662, BUILD / "win32/swds.dll"),
               ("rewind-qa", 28663, BUILD / "win32-qa/swds.dll")]
    selection = sys.argv[1:]
    if "garey-alpha" in selection or not selection and (BUILD / "hitbox_fix-bin-2.0.3.zip").exists():
        targets.append(("garey-alpha", 28664, None))
    reports = {}
    for tag, port, engine in targets:
        if selection and tag not in selection:
            continue
        reports[tag] = run(tag, port, engine)
        print(tag, reports[tag]["initial_grid"].strip(), flush=True)
        (BUILD / f"verify-{tag}.json").write_text(json.dumps(reports[tag], indent=2) + "\n", encoding="utf8")
    if {"public", "rewind-release", "rewind-qa"} <= reports.keys():
        assert all(reports[k]["initial_grid"] == reports["public"]["initial_grid"] for k in ("rewind-release", "rewind-qa"))


if __name__ == "__main__":
    main()
