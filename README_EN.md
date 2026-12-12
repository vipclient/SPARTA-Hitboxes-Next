# SPARTA Hitboxes Next

[SPARTA Hitboxes MM v0.8.0-rc5](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.8.0-rc5) is a single Metamod-R plugin for stock ReHLDS and ReGameDLL_CS. It checks weapon traces against server-side player MDL hitboxes and restores lag-compensated poses from the shooter's packet history. Engine replacements, binary patches, AMX Mod X, and ReAPI are not required.

Copy the Windows x86 DLL (`211 KB`) or Linux i386 SO (`275 KB`) into `cstrike/addons/sparta_hitboxes/`, add one line to Metamod's `plugins.ini`, and restart the server. Hitboxes follow the server's collision model; client-side or per-viewer visual overrides can show different silhouettes.

## Fixes and improvements in v0.8.0-rc5

Summary of changes since `v0.8.0-rc3`.

### Poses and hitbox accuracy

- Lower-body gait (`gaitsequence`) now applies to all living animations, including single-blend weapon reloads and C4 planting. Previously the legs stayed frozen during reload while moving, crouching, or jumping (up to `15.1 u` drift).
- Added the client's Shift-walk torso offset (`blending[0] -= 26`), including during animation blends, removing up to `6.8 u` of head offset.
- Jump transitions now reset `gaitFrame` to `0` to match the CS 1.6 client.
- Fixed uninitialized `{0, 0}` blends (removing the `-90°` torso twist on bots and first frames), aligned 9-way blend scaling with the client, and added 2-blend `R_StudioPlayerBlend` handling.
- 200 ms animation transitions now preserve the previous `gaitYaw` and freeze `prevframe` at the switch point (fixing up to `6.0 u` of head drift).
- Active lower-body gait is always applied even before `gaitFrame` history warms up (fixing up to `18.9 u` leg offset on bots and fresh spawns).
- Upgraded both ray (`clipBox`) and knife hull (`sweepBox`) intersection to `double`. Traces starting inside overlapping hitboxes now return a normalized normal and pick the box with the nearest center.

### Lag compensation and compatibility

- Historical pose matching now checks adjacent packet brackets against the rewound ReHLDS origin, allows a `1.0 s` packet-loss window, and supports single-packet fallback.
- Added intermediate packet checks for death, `EF_NOINTERP`, and `> 64 u` teleports matching ReHLDS `SV_SetupMove`, plus clean resets on spectator transitions, ladders, swimming, and PVS exits.
- Fixed `groupinfo` filtering to match GoldSrc `SV_ClipToLinks` and excluded `FL_KILLME` / `FL_SPECTATOR` entities.
- With `sparta_hb_native_supercede 1` (for servers running AMX Mod X Fun), knife `TraceLine` hits (`<= 96 u`) are now recalculated while filtering sticky `trace_flags` on long `UpdateStatusBar` traces. `set_user_hitzones` restrictions and `MRES_OVERRIDE` hooks keep priority.

### Performance and size

| Metric | `v0.8.0-rc3` | `v0.8.0-rc5` | Difference |
| --- | --- | --- | --- |
| Evaluated bones (`urban.mdl`, 53-bone VIP) | `53` | `22` | `2.55×–3.24×` faster |
| Coarse bounding radius | `2532.1 u` | `228.3 u` | `11.1×` tighter (+ 3D AABB) |
| Skeleton builds (GoldClient 30/30 test) | `139` | `77` | `-44.6%` (per-tick cache) |
| Recursive `retrace` calls (GoldClient 30/30) | `102` | `45` | `-55.9%` |
| Linux `sparta_hitboxes_mm_i386.so` | `6.72 MB` | `275 KB` | `25.0×` smaller |
| Release ZIP (Windows + Linux) | `739 KB` | `233 KB` | `3.17×` smaller |

- Added `sparta_hb_status reset` and counters for culling, cache hits, skipped retraces, and average skeleton build time.

[Install and build](src/metamod/README.md) · [Verification](docs/VERIFICATION_MM_RU.md) · [Changelog](CHANGELOG.md) · [Russian documentation](README.md)

## Archived release

[Dev 7.1 Unified](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.7.1-dev7.1) used a replacement engine and did not require Metamod. Its [installation guide](docs/INSTALL_RU.md) and [verification notes](docs/VERIFICATION_RU.md) remain available for existing deployments and rollback.
