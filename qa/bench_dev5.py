"""Head-to-head local CPU & cache micro-benchmark: Dev 5 vs Dev 4 on a 53-bone VIP model."""

import argparse
import json
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import tempfile
import time

from test_matrix import PUBLIC, assets, settle, visible_body, write
from verify_public import DEFAULT_DONOR, fixture, rcon


def bench_engine(label, engine_path, game_dir, model_name, port, iterations):
    available, _ = assets(game_dir)
    models = {model_name: available[model_name]}
    root = Path(tempfile.mkdtemp(prefix=f"bench-{label}-", dir=engine_path.parents[1]))
    pwd = secrets.token_hex(12)
    fixture(DEFAULT_DONOR, root, "stock", pwd, None)
    dest = root / "swds.dll"
    dest.unlink()
    shutil.copyfile(engine_path, dest)
    game = root / "cstrike"
    for _, rels in models.values():
        for rel in rels:
            dst = game / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            if dst.is_file():
                dst.unlink()
            shutil.copyfile(game_dir / rel, dst)
    amxx = game / "addons/amxmodx"
    from test_matrix import compile_fixture
    body_values = [visible_body((game_dir / m[1][0]).read_bytes()) for m in models.values()]
    compiled = compile_fixture(root, models, body_values)
    shutil.copyfile(compiled, amxx / "plugins/matrix_qa.amxx")
    shutil.copyfile(PUBLIC / "build/sparta_hitboxes_public.amxx", amxx / "plugins/sparta_hitboxes_public.amxx")
    shutil.copyfile(PUBLIC / "build/sparta_hitboxes_public_amxx.dll", amxx / "modules/sparta_hitboxes_public_amxx.dll")
    write(amxx / "configs/plugins.ini", "sparta_hitboxes_public.amxx\nmatrix_qa.amxx\n")
    write(amxx / "configs/modules.ini", "reapi\nsparta_hitboxes_public\n")
    write(amxx / "configs/sparta_hitboxes_public.cfg", "sparta_hbp_mode 2\n")
    write(amxx / "configs/sparta_hitboxes_public_models.ini", "".join(f"{k} {v[0]}\n" for k, v in models.items()))
    with (game / "server.cfg").open("a", encoding="ascii") as s:
        s.write("\nsv_lan 1\nmax_queries_sec 1000\nmax_queries_sec_global 1000\n")

    launch = subprocess.STARTUPINFO()
    launch.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    launch.wShowWindow = 0
    proc = subprocess.Popen([str(root / "hlds.exe"), "-console", "-nomaster", "-insecure", "-game", "cstrike",
                             "+ip", "127.0.0.1", "-port", str(port), "+maxplayers", "32", "+map", "de_dust2"],
                            cwd=root, startupinfo=launch, creationflags=subprocess.CREATE_NEW_CONSOLE)
    try:
        for _ in range(40):
            if proc.poll() is not None:
                raise RuntimeError(f"HLDS exited: {root}")
            try:
                if "2 plugins, 2 running" in rcon(port, pwd, "amxx plugins"):
                    break
            except (OSError, ValueError):
                pass
            time.sleep(0.25)
        boot = re.search(r"shooter=(\d+) target=(\d+)", rcon(port, pwd, "hbq_boot"))
        assert boot, "boot failed"
        shooter, target = int(boot[1]), int(boot[2])
        rcon(port, pwd, "hbq_model 0 1")
        settle(lambda c: rcon(port, pwd, c), model_name)
        rcon(port, pwd, "sv_sparta_hitbox_rewind 1")
        try:
            rcon(port, pwd, "sv_sparta_hitbox_status reset")
        except Exception:
            pass
        # Warm up model envelope & OS pages
        rcon(port, pwd, f"sv_sparta_qa_trace {shooter} {target} 10 0 0")
        try:
            rcon(port, pwd, "sv_sparta_hitbox_status reset")
        except Exception:
            pass
        seqs = (4, 6, 10, 15, 60)
        t0 = time.perf_counter()
        last_line = ""
        for i in range(iterations):
            seq = seqs[i % len(seqs)]
            scen = 1 if (i % 5 == 0) else 0
            last_line = rcon(port, pwd, f"sv_sparta_qa_trace {shooter} {target} {seq} 0 {scen}").strip()
        elapsed_ms = (time.perf_counter() - t0) * 1000.0
        status = rcon(port, pwd, "sv_sparta_hitbox_status").strip()
        return {
            "label": label,
            "model": model_name,
            "iterations": iterations,
            "total_rays": iterations * 138,
            "wall_ms": round(elapsed_ms, 2),
            "ms_per_iter": round(elapsed_ms / iterations, 3),
            "status": status,
            "sample_qa": last_line,
        }
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=8)
        shutil.rmtree(root, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--v4", type=Path, required=True)
    parser.add_argument("--v5", type=Path, required=True)
    parser.add_argument("--game", type=Path, default=Path(r"C:\CS16Server\cstrike"))
    parser.add_argument("--model", default="vip_rbs_ct")
    parser.add_argument("--iterations", type=int, default=60)
    parser.add_argument("--report", type=Path, required=True)
    args = parser.parse_args()
    r4 = bench_engine("dev4", args.v4, args.game, args.model, 28770, args.iterations)
    r5 = bench_engine("dev5", args.v5, args.game, args.model, 28772, args.iterations)
    out = {"dev4": r4, "dev5": r5}
    args.report.write_text(json.dumps(out, indent=2) + "\n", encoding="utf8")
    print("DEV 4:", r4["wall_ms"], "ms |", r4["status"])
    print("DEV 5:", r5["wall_ms"], "ms |", r5["status"])


if __name__ == "__main__":
    main()
