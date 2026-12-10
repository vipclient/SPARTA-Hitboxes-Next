"""Live strafing real-client GoldClient A/B test comparing Dev 4 vs Dev 3 vs Garey27 3.0.1."""

import argparse
from contextlib import ExitStack, contextmanager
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
import winreg

from test_matrix import NEXT, PROJECT, PUBLIC, WORKSPACE, assets, settle, visible_body, write
from verify_public import DEFAULT_DONOR, fixture, rcon
from loopback_delay import LoopbackDelay

sys.path.insert(0, str(PROJECT / "qa"))
from client import copy_client, SCREEN, REGISTRY_VALUES


MODE_MAP = {"strafe": 0, "backflip": 1, "vip_crouch": 2}


def compile_strafe_fixture(directory, names, body_values, view_offset=0.0, mode=0):
    inc = directory / "matrix_models.inc"
    write(inc, "new const g_szModel[][] = {\n" + ",\n".join(f'    "{model}"' for model in names) + "\n}\n"
               + "new const g_iBody[] = {" + ", ".join(map(str, body_values)) + "}\n"
               + f"new const Float:g_fViewOffset = {view_offset:.3f}\n"
               + f"new const g_iQaMode = {mode}\n")
    compiler = WORKSPACE / "test/kompilator/amxxpc.exe"
    target = directory / "strafe_qa.amxx"
    completion = subprocess.run([str(compiler), str(Path(__file__).with_name("strafe_qa.sma")),
                                 "-i" + str(compiler.parent / "include"), "-i" + str(directory), "-o" + str(target)],
                                cwd=compiler.parent, check=True, capture_output=True, text=True)
    if "warning " in completion.stdout.lower():
        raise RuntimeError(completion.stdout)
    return target


@contextmanager
def strafe_server(directory, source, models, port, engine, view_offset=0.0, competitor=None, mode=0):
    staging = directory / "server"
    staging.mkdir()
    pwd = secrets.token_hex(12)
    fixture(DEFAULT_DONOR, staging, "fixer" if competitor == "3.0.1" else "stock", pwd, PROJECT / "build/hitbox_fixer-3.0.1.zip")
    dest = staging / "swds.dll"
    dest.unlink()
    shutil.copyfile(engine, dest)
    game = staging / "cstrike"
    for _, paths in models.values():
        for relative in paths:
            target = game / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            if target.is_file():
                target.unlink()
            shutil.copyfile(source / relative, target)
    amxx = game / "addons/amxmodx"
    body_values = [visible_body((source / model[1][0]).read_bytes()) for model in models.values()]
    compiled = compile_strafe_fixture(directory, models, body_values, view_offset, mode)
    shutil.copyfile(compiled, amxx / "plugins/strafe_qa.amxx")
    shutil.copyfile(PUBLIC / "build/sparta_hitboxes_public.amxx", amxx / "plugins/sparta_hitboxes_public.amxx")
    shutil.copyfile(PUBLIC / "build/sparta_hitboxes_public_amxx.dll", amxx / "modules/sparta_hitboxes_public_amxx.dll")
    write(amxx / "configs/plugins.ini", "sparta_hitboxes_public.amxx\nstrafe_qa.amxx\n")
    write(amxx / "configs/modules.ini", "reapi\nsparta_hitboxes_public\n")
    write(amxx / "configs/sparta_hitboxes_public.cfg", f"sparta_hbp_mode {0 if competitor else 2}\n")
    write(amxx / "configs/sparta_hitboxes_public_models.ini", "".join(f"{key} {value[0]}\n" for key, value in models.items()))
    with (game / "server.cfg").open("a", encoding="ascii") as stream:
        stream.write('\nsv_lan 1\nmp_autoteambalance 0\nmp_limitteams 0\nsv_allowdownload 1\n'
                     'max_queries_sec 200\nmax_queries_sec_global 200\n')
    launch = subprocess.STARTUPINFO()
    launch.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    launch.wShowWindow = 0
    proc = subprocess.Popen([str(staging / "hlds.exe"), "-console", "-nomaster", "-insecure", "-game", "cstrike",
                             "+ip", "127.0.0.1", "-port", str(port), "+maxplayers", "32", "+map", "de_dust2", "-condebug"],
                            cwd=staging, startupinfo=launch, creationflags=subprocess.CREATE_NEW_CONSOLE)

    def call(command):
        for attempt in range(3):
            try:
                return rcon(port, pwd, command)
            except (OSError, ValueError):
                if attempt == 2 or proc.poll() is not None:
                    raise
                time.sleep(0.1)

    try:
        for _ in range(35):
            if proc.poll() is not None:
                raise RuntimeError(f"HLDS exit: {staging}")
            try:
                plugins = call("amxx plugins")
                if "2 plugins, 2 running" in plugins:
                    break
            except (OSError, ValueError):
                pass
            time.sleep(0.25)
        else:
            raise RuntimeError(f"strafe fixture did not start: {staging}")
        boot = re.search(r"shooter=(\d+) target=(\d+)", call("hbq_boot"))
        assert boot and boot[1] != "0" and boot[2] != "0", boot
        yield call, staging
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=8)


def run_case(args):
    active = subprocess.check_output(["powershell", "-NoProfile", "-Command",
                                      "Get-Process hl,cstrike -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Id; exit 0"])
    if active.strip():
        raise RuntimeError("CS is already running.")
    available, _ = assets(args.game)
    models = {args.model: available[args.model]}
    root = Path(tempfile.mkdtemp(prefix="actual-strafe-", dir=NEXT / "build"))
    client = root / "client"
    copy_client(args.client, client)
    game = client / "cstrike"
    for _, paths in models.values():
        for relative in paths:
            dest = game / relative
            dest.parent.mkdir(parents=True, exist_ok=True)
            if dest.is_file():
                dest.unlink()
            shutil.copyfile(args.game / relative, dest)
    for name in ("autoexec.cfg", "userconfig.cfg"):
        write(game / name, "// Isolated Strafe QA\n")
    poll = game / "hbq_poll.cfg"
    idle = "wait\n" * 35 + "exec hbq_poll.cfg\n"
    write(poll, idle)
    write(game / "hbq_start.cfg", "cl_minmodels 0\nengine_no_focus_sleep 0\ngl_vsync 0\nfps_max 100\nexec hbq_poll.cfg\n")
    result = {"fixture": str(root), "client_sha256": hashlib.sha256((client / "hl.exe").read_bytes()).hexdigest(),
              "model": args.model, "mode": args.mode, "view_offset": args.view_offset, "rewind": args.rewind,
              "competitor": args.competitor, "connected": False}
    before = {}
    with winreg.CreateKey(winreg.HKEY_CURRENT_USER, SCREEN) as key:
        for value in REGISTRY_VALUES:
            try:
                before[value] = winreg.QueryValueEx(key, value)
            except FileNotFoundError:
                before[value] = None
    process = None
    try:
        with ExitStack() as contexts:
            call, staging = contexts.enter_context(strafe_server(root, args.game, models, args.port, args.engine,
                                                                 args.view_offset, args.competitor, MODE_MAP[args.mode]))
            call(f"sv_sparta_hitbox_rewind {int(args.rewind)}")
            result["server_version"] = call("version")
            result["engine_sha256"] = hashlib.sha256(args.engine.read_bytes()).hexdigest()
            result["meta"] = call("meta list")
            relay = contexts.enter_context(LoopbackDelay(args.port, args.delay_ms, args.drop_every)) if (
                args.delay_ms or args.drop_every) else None
            connect_port = relay.port if relay else args.port
            process = subprocess.Popen([str(client / "hl.exe"), "-steam", "-insecure", "-nosingle", "-sw", "-game", "cstrike",
                                        "-windowed", "-w", "1024", "-h", "768", "-console", "-condebug", "+clientport", str(args.port + 1),
                                        "+name", "SPARTA_Strafe_QA", "+connect", f"127.0.0.1:{connect_port}", "+exec", "hbq_start.cfg"],
                                       cwd=client)
            log = client / "qconsole.log"
            srv = staging / "qconsole.log"

            def contents(path):
                return path.read_text(encoding="latin1", errors="replace") if path.is_file() else ""

            def action(text):
                updated = poll.with_suffix(".tmp")
                write(updated, text)
                updated.replace(poll)

            def wait_until(pred, sec):
                end = time.monotonic() + sec
                while time.monotonic() < end and process.poll() is None:
                    if pred():
                        return True
                    time.sleep(0.25)
                return False

            result["connected"] = wait_until(lambda: "SPARTA_Strafe_QA" in call("status"), 35)
            if result["connected"]:
                if relay:
                    relay.connected.set()
                call("hbq_model 0 1")
                chosen = settle(call, args.model)
                result["indices"] = list(chosen)
                call("hbq_strafe_start")
                time.sleep(0.35)
                previous = len(contents(srv))
                marker = "HBQ_STRAFE_DONE"
                repeated = "\n" + "wait\n" * 28
                attack = "+attack\n" + "wait\n" * 22 + "-attack\n"
                case = f"clear\nhideconsole\ncancelselect\nhbq_view{repeated}weapon_ak47{repeated}snapshot{repeated}{attack}{repeated}echo {marker}\n"
                action(case + "wait\n" * 80 + "exec hbq_poll.cfg\n")
                confirmed = wait_until(lambda: marker in contents(log), 14)
                action(idle)
                shots = [line.strip() for line in contents(srv)[previous:].splitlines()
                         if any(tag in line for tag in ("HBQ view ", "HBQ player_fire ", "HBQ player_shot "))]
                result["client_finished"] = confirmed
                result["server_events"] = shots
                result["screenshots"] = sorted(str(p) for p in client.rglob("de_dust2*") if p.suffix.lower() in (".bmp", ".tga", ".png"))
                try:
                    result["hitbox_status"] = call("sv_sparta_hitbox_status").strip()
                except Exception:
                    result["hitbox_status"] = None
            if relay:
                result["network"] = {"delay_each_way_ms": args.delay_ms, "drop_every": args.drop_every, **relay.status()}
    finally:
        if process is not None and process.poll() is None:
            process.terminate()
            process.wait(timeout=8)
        with winreg.CreateKey(winreg.HKEY_CURRENT_USER, SCREEN) as key:
            for value, old in before.items():
                if old is not None:
                    winreg.SetValueEx(key, value, 0, old[1], old[0])
                else:
                    try:
                        winreg.DeleteValue(key, value)
                    except FileNotFoundError:
                        pass
        args.report.write_text(json.dumps(result, indent=2) + "\n", encoding="utf8")
        shot_count = sum(1 for l in result.get("server_events", []) if "HBQ player_fire " in l)
        hit_count = sum(1 for l in result.get("server_events", []) if "HBQ player_shot " in l)
        print(f"RESULT {args.report.name}: hits={hit_count}/{shot_count} status={result.get('hitbox_status')}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", type=Path, required=True)
    parser.add_argument("--client", type=Path, required=True)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--model", default="sparta_qa_wide")
    parser.add_argument("--mode", choices=("strafe", "backflip", "vip_crouch"), default="strafe")
    parser.add_argument("--port", type=int, default=28760)
    parser.add_argument("--view-offset", type=float, default=0.0)
    parser.add_argument("--rewind", action="store_true")
    parser.add_argument("--competitor", choices=("3.0.1",))
    parser.add_argument("--delay-ms", type=int, default=35)
    parser.add_argument("--drop-every", type=int, default=20)
    parser.add_argument("--report", type=Path, required=True)
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
