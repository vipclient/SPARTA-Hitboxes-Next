# SPARTA Hitboxes Next

[SPARTA Hitboxes MM v0.8.0-rc5](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.8.0-rc5) is a single Metamod-R plugin for stock ReHLDS and ReGameDLL_CS. It evaluates weapon traces against server-selected player MDL hitboxes with CS 1.6 `client.dll` animation parity and replays lag-compensated poses from the shooter's packet history. AMX Mod X and ReAPI are optional.

Copy the Windows x86 DLL (`211 KB`) or Linux i386 SO (`275 KB`) into `cstrike/addons/sparta_hitboxes/`, add one platform entry to Metamod's `plugins.ini`, and restart. Hitboxes follow the server's collision model; client-side or per-viewer visual overrides can show different silhouettes.

### Key improvements in v0.8.0-rc5

- **CS 1.6 `client.dll` animation parity:** lower-body gait overlay on all living sequences (including 1-blend reloads and C4 planting), Shift-walk (`seq 3`) `-26` yaw blend offset, jump (`seq 6`) `gaitFrame = 0` reset, exact 9-way blend scaling, 2-blend `R_StudioPlayerBlend`, and accurate 200 ms sequence transitions.
- **Precision & lag compensation:** double-precision OBB ray (`clipBox`) and knife hull (`sweepBox`) intersection, unit `startsolid` normal with closest-center overlap tie-breaking, segment-projected ReHLDS origin matching across adjacent packet brackets, 1.0 s packet-loss window, single-packet LAN/PVS fallback, and ReHLDS `SV_SetupMove` intermediate `deadflag` parity.
- **Performance & footprint:** hitbox-chain bone pruning (`53 -> 22`, `2.55x–3.24x` faster skeleton builds), tight RLE coarse bounds (`2532u -> 228u`), conservative 3D AABB culling, per-tick `GeometryCache` (`-35%` to `-45%` fewer builds), closer-hit `retrace_skip` (`-36%` to `-56%` fewer recursive retraces), and a `25.3x` smaller Linux `.so` (`7.05 MB -> 275 KB`).
- **AMX Mod X Fun compatibility:** on servers running AMX Mod X Fun with standard hit zones, set `sparta_hb_native_supercede 1` to verify and recalculate unchanged engine traces reported as `MRES_SUPERCEDE` (both firearms and knife `TraceLine <= 96u`, guarded against sticky `trace_flags`). Custom `set_user_hitzones` vetoes and `MRES_OVERRIDE` are always respected.

[Install and build](src/metamod/README.md) · [Verification](docs/VERIFICATION_MM_RU.md) · [Changelog](CHANGELOG.md) · [Russian documentation](README.md)

## Archived release

[Dev 7.1 Unified](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.7.1-dev7.1) used a replacement engine and did not require Metamod. Its [installation guide](docs/INSTALL_RU.md) and [verification notes](docs/VERIFICATION_RU.md) remain available for existing deployments and rollback.
