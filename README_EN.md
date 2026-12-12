# SPARTA Hitboxes Next

[SPARTA Hitboxes MM v0.8.0-rc5](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.8.0-rc5) is a single Metamod-R plugin for stock ReHLDS and ReGameDLL_CS. It evaluates weapon traces against server-selected player MDL hitboxes with CS 1.6 `client.dll` animation parity and replays lag-compensated poses from the shooter's packet history. AMX Mod X and ReAPI are optional.

Copy the Windows x86 DLL (`211 KB`) or Linux i386 SO (`275 KB`) into `cstrike/addons/sparta_hitboxes/`, add one platform entry to Metamod's `plugins.ini`, and restart. Hitboxes follow the server's collision model; client-side or per-viewer visual overrides can show different silhouettes.

## Changelog (v0.8.0-rc5 vs v0.8.0-rc3)

### Hitbox & Pose Accuracy (CS 1.6 `client.dll` Parity)

- **Lower-body gait on all living sequences:** `gaitsequence` now overlays all living animations (`sequence < 101`, excluding `swim 8/9`), including 1-blend weapon reloads (`ref_reload_*`, `crouch_reload_*`) and C4 planting (`shoot_c4`), fixing up to **`15.12 u`** of leg drift.
- **Shift-walk (`gaitsequence == 3`, `walk`):** applies the exact `client.dll` (`VA 0x1005cd36`) `blending[0] -= 26` yaw offset on both current poses and 200 ms transitions, eliminating up to **`6.80 u`** of head offset.
- **Jump entry (`gaitsequence == 6`, `jump`):** resets `gaitFrame = 0` on jump transition (`client.dll VA 0x1005cd01`) to match client leg phase.
- **Blending & 200 ms transitions:** fixes uninitialized `{0, 0}` blends (preventing `-90°` torso twist), matches `client.dll` 9-way blend scaling (`VA 0x1005cfdc`) and `gaitFrame` wrapping, implements 2-blend `R_StudioPlayerBlend`, and uses historical `previous.gaitYaw` with frozen `prevframe` during 200 ms transitions (fixing up to **`6.04 u`** head drift).
- **Bots & first-frame gait:** always applies active lower-body gait with a safe frame-`0` fallback (fixing up to **`18.90 u`** leg offset).
- **Double-precision geometry:** upgrades both OBB ray (`clipBox`, up to `8192 u`) and knife hull (`sweepBox`) intersection to `double`, returns unit normals on `startsolid`, and tie-breaks overlapping `startsolid` hitboxes by closest center.

### Lag Compensation & Compatibility

- **Robust historical rewind (`historical()`):** searches adjacent packet brackets `[d0-1..d0+2]` with geometric segment projection of ReHLDS rewound origin, extends the packet-loss window to `1.0 s`, adds single-packet LAN/PVS fallback (`single_pkt`) with frame advance, and matches ReHLDS `SV_SetupMove` intermediate `deadflag`/teleport/`EF_NOINTERP` scanning.
- **Clean resets & entity guards:** resets state on `EF_NOINTERP`, spectator mode, PVS exit, `> 64 u` axis teleports, and ladders/swimming; matches GoldSrc `SV_ClipToLinks` `groupinfo` rules and filters `FL_KILLME | FL_SPECTATOR`.
- **AMX Mod X Fun (`sparta_hb_native_supercede 1`):** extends verified `MRES_SUPERCEDE` recalculation to knife `TraceLine` (`<= 96 u`) while guarding against sticky `gpGlobals->trace_flags` on `2048 u` `UpdateStatusBar` traces. `set_user_hitzones(..., 0)` vetoes and `MRES_OVERRIDE` are always respected.

### Performance, Telemetry & Footprint

| Metric | `v0.8.0-rc3` | `v0.8.0-rc5` | Improvement |
| --- | --- | --- | --- |
| Evaluated bones (`urban.mdl` / 53-bone VIP) | `53` bones | `22` bones | **2.55×–3.24× faster** |
| RLE coarse bounding radius | `2532.1 u` | `228.3 u` | **11.1× tighter** (+ 3D AABB) |
| Skeleton builds (GoldClient 30/30, 70 ms + 5%) | `139` | `77` | **-44.6%** (`GeometryCache`) |
| Recursive `retrace` calls (GoldClient 30/30) | `102` | `45` | **-55.9%** (`retrace_skip`) |
| Linux `sparta_hitboxes_mm_i386.so` size | `6.72 MB` | `275 KB` | **25.0× smaller** |
| Release ZIP size (Win + Linux) | `739 KB` | `233 KB` | **3.17× smaller** |

- Added `sparta_hb_status reset` and detailed telemetry (`single_pkt`, `coarse_rej`, `aabb_rej`, `cache_hits`, `retrace_skip`, `builds`, `avg_build_us`). See [CHANGELOG.md](CHANGELOG.md) for the full chronological log and [docs/VERIFICATION_MM_RU.md](docs/VERIFICATION_MM_RU.md) for verification details.

[Install and build](src/metamod/README.md) · [Verification](docs/VERIFICATION_MM_RU.md) · [Changelog](CHANGELOG.md) · [Russian documentation](README.md)

## Archived release

[Dev 7.1 Unified](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.7.1-dev7.1) used a replacement engine and did not require Metamod. Its [installation guide](docs/INSTALL_RU.md) and [verification notes](docs/VERIFICATION_RU.md) remain available for existing deployments and rollback.
