<div align="center">

# 🛡️ SPARTA Hitboxes Next · Dev 5

**Engine-level historical pose, gait, transition, and crouch-hull rewind for Counter-Strike 1.6 (ReHLDS + ReGameDLL_CS + AMX Mod X 1.10)**

[![ReHLDS Base](https://img.shields.io/badge/ReHLDS-550f2d6-blue?style=flat-square)](https://github.com/rehlds/ReHLDS)
[![Platforms](https://img.shields.io/badge/Platform-Linux%20i386%20%7C%20Windows%20x86-2ea44f?style=flat-square)](#building-from-source)
[![Parity](https://img.shields.io/badge/Win32%20%E2%86%94%20Linux%20QEMU-100%25%20Bit--Parity-brightgreen?style=flat-square)](docs/VERIFICATION_DEV5_RU.md)
[![Avg Build](https://img.shields.io/badge/Bone%20Build-27.97%20%C2%B5s%20avg-informational?style=flat-square)](#performance)
[![License](https://img.shields.io/badge/License-GPLv2%20%2B%20HL%20Exception-lightgrey?style=flat-square)](LICENSE)

[🇷🇺 Русская документация (полная)](README.md) · [📐 Architecture (RU)](docs/ARCHITECTURE_RU.md) · [⚖️ Comparison vs Garey27 (RU)](docs/COMPARISON_GAREY27_RU.md) · [🧪 Verification Report (RU)](docs/VERIFICATION_DEV5_RU.md)

</div>

---

## Overview

Stock **ReHLDS** lag compensation (`SV_SetupMove`) rewinds only entity `origin`, leaving animation `sequence`, `frame`, `angles`, `blending`, lower-body gait phase (`gaitframe` / `gaityaw`), 200 ms sequence transitions, and `usehull` crouch boxes in the server's live state.

**SPARTA Hitboxes Next Dev 5** pairs two open-source components:
1. **`SPARTA Hitboxes Public 1.1.0`** (`src/public/`): AMX Mod X native module + Pawn plugin that validates custom MDL SHA-256 and hitbox groups and synchronizes server collision indices with third-party skin plugins (`packet == collision == member`).
2. **`SPARTA Hitboxes Next Dev 5`** (`patch/` + `src/rewind/`): a clean, reproducible C++17 ReHLDS patch (pinned to commit `550f2d62f13f4ebeb029c1d9d1c212133202611d`) that restores client-faithful historical poses, gait, transitions, and crouch hulls inside ReHLDS without mutating `ent->v.mins/maxs/FL_DUCKING` and without changing the stock `R_StudioHull` ABI.

## Key Engineering Highlights (Dev 5)

- **Hitbox-Chain Bone Pruning & Precomputed Gait Mask:** Computes once per map the exact ascending topological chain of bones referenced by hitboxes (`53–55 → 22` bones on stock `urban`/`leet` and custom VIP skins — up to **2.5×** less bone math with **100% bit-identical hitboxes**).
- **Per-Command Studio Plane Caching (`SV_SpartaStudioHulls`):** Caches built hitbox planes and hitgroups per command for shotgun pellets, wallbangs, and burst traces without copying into global `bonetransform` and without touching `studio_rehlds.h` / `R_StudioHull`.
- **Client-Faithful CS 1.6 Gait & Transition Pipeline:** Per-observer packet gait tracker (`SV_SpartaRecordClientFrame` + `stepGait`) reproducing `StudioEstimateGait`, `CalculateYawBlend` (`±120°` backward flip), animated `gaitframe`, 200 ms transition slerp **before** gait overlay, `gaitsequence == 0` ladder/swim protection, single-packet PVS-exit fallback, and `STUDIO_X/Y/Z` `motiontype` handling.
- **Tight RLE Coarse Radius + 3D Ray-Slab Culling:** Scans seqgroup-0 RLE position channels once per map to reduce coarse radius from ~2559u down to **223–257u**, paired with double-precision 3D ray-segment slab tests before bone setup and before hull plane setup.
- **Non-Mutating Crouch Hull Rewind for Knife / `TraceHull`:** Restores historical `usehull` (respecting `mp_hullbounds_sets`) inside `SV_HullForEntity` with 3D swept-box culling while keeping live player physics untouched (`physical=1`).
- **Linux i386 ELF Contiguity Guard:** Automatic `PT_LOAD` gap detection in `build_linux.py` eliminates LLD `--rosegment` 4 KB unmapped page holes that crash AMX Mod X signature scanners.
- **Zero Overhead When Disabled + Live Microsecond Telemetry:** Default `sv_sparta_hitbox_rewind 0`; console command `sv_sparta_hitbox_status [reset]` reports `builds`, `cache_hits`, `plane_hits`, `pruned_bones`, `build_us`, and `avg_build_us`.

## Summary of Local Verification

| Check | Result |
| --- | --- |
| C++17 unit tests (`pose_test.cpp`) | Passed under **MSVC x86 `/W4 /WX`** and **Zig Clang `-Wall -Wextra -Werror -fno-rtti -fno-exceptions`** |
| Win32 ↔ Linux i386 QEMU parity | **100% bit-for-bit match** across all poses and all **12** advanced scenarios (`0` ELF `PT_LOAD` gaps) |
| 46 custom MDL matrix (`22,880` historical rays) | **44/46** synchronized (`2` broken-hitgroup models safely rejected), `0` reference diffs, **22** active bones, **56,680** plane cache hits, `32/32` slot check with `0` AMXX errors |
| Local CPU micro-benchmark (`vip_rbs_ct`, 53 → 22 bones, 120 cmds / 24,360 rays) | **`27.97 µs` avg** per full bone+AABB build (`3.356 ms` total), `3,720` pruned bones, `43,992` bone hits, `19,632` plane hits |
| Automated GoldClient UDP tests (`35 ms` each way + `1/20` drop) | Stationary visible: **3/3**, empty: **0/3**; Live strafe visible: **3/3** (vs **0/3** on Garey27 3.0.1 and Dev 3), empty: **0/3**; Backward `±120°` flip: **2/3**; Real 53-bone crouched VIP skin (`vip_rbs_ct`): **3/3** |

> **Honest scope boundary:** All tests were executed on local Win32/Linux QEMU fixtures and an automated local GoldClient loopback relay (`35 ms` + `1/20` drop). Live internet player gameplay and live 32/32 public server CPU load have not yet been tested.

## Building from Source

```bash
git clone https://github.com/rehlds/ReHLDS.git rehlds-sparta
git -C rehlds-sparta checkout 550f2d62f13f4ebeb029c1d9d1c212133202611d
git -C rehlds-sparta apply patch/SPARTA-ReHLDS-Rewind-Candidate.patch
python3 src/rewind/build_linux.py ./rehlds-sparta ./out/linux-i386
python3 src/rewind/build_win.py ./rehlds-sparta ./out/win32
```

## License

Based on [ReHLDS](https://github.com/rehlds/ReHLDS) under **GNU GPLv2 + Half-Life Engine Special Exception** — see [LICENSE](LICENSE).
