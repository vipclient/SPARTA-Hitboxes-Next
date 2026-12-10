# Changelog — SPARTA Hitboxes Next

## Dev 5 (`3.15.0.0-sparta-rewind-dev5`)
- **Hitbox-chain bone pruning (`activeBones`)**: precomputes once per map only the ascending chain of bones referenced by hitboxes (`53–55 → 22` bones on stock & VIP models, ~2.5× less bone computation with 100% bit-identical hitboxes).
- **Precomputed lower-body gait mask & one-time MDL validation (`SV_SpartaEnsureEnvelope`)**: eliminates per-shot `Q_strncmp` loops and removes redundant per-packet header validation from `SV_SpartaRecordClientFrame`.
- **Per-command Studio plane & hull cache (`SV_SpartaStudioHulls`)**: caches built hitbox planes and hitgroups per command without copying into global `bonetransform` and without modifying the stock `R_StudioHull` ABI (`studio_rehlds.h` untouched).
- **Animation & physics accuracy fixes**:
  - Preserves upper-body `frame` interpolation across lower-body `gait` changes (`a.gait != b.gait`), and advances `frame` via `advanceFrame` on `sequence` changes.
  - Encodes both yaw and pitch blends accurately during 200 ms transitions for 9-way and 2-blend `prevSeq`.
  - Adds client-matching `STUDIO_X | STUDIO_Y | STUDIO_Z` `motiontype` zeroing.
  - Fixes x87/SSE2 float-wrap boundary on `gaitFrame` (`-2.22e-16 → period`).
  - Supports historical crouch hull fallback when `sv_clienttrace == 0` and adds 3D Minkowski-difference slab culling (`segmentIntersectsExpandedBounds`) for `TraceHull` / knife traces.
- **Microsecond CPU telemetry**: adds `plane_hits`, `pruned_bones`, `build_us`, `avg_build_us`, and `sv_sparta_hitbox_status reset`.
- **Expanded verification**: 12 Win32 ↔ Linux i386 QEMU parity scenarios (`100%` bit-parity), 46-MDL matrix (`56,680` plane hits, `352/352` bit-parity with Dev 4), `vip_rbs_ct` local CPU micro-benchmark (`27.97 µs` avg build), and 8 automated GoldClient real-combat scenarios (stationary, strafe, backward `±120°` flip, crouched 53-bone VIP skin, empty controls, Garey27 3.0.1 control).

## Dev 4 (`3.15.0.0-sparta-rewind-dev4`)
- Fixed Dev 3 critical torso double-rotation / `gaityaw` strafe bug via per-observer `SV_SpartaRecordClientFrame` + `sparta_pose::stepGait` (`StudioEstimateGait`, `CalculateYawBlend`, `StudioProcessGait`, `±120°` backward flip, animated `gaitframe`).
- Fixed GoldClient-discovered idle-entity `stepGait` initialization (`gaitYaw = wrap180(viewYaw)`, `encodePitchBlend`, `{0, 0}` blend guard).
- Reordered 200 ms sequence transition slerp **before** lower-body gait overlay (matching CS 1.6 client) and added `gaitsequence == 0` ladder/swim protection.
- Added single-packet PVS-exit fallback (`pnextstate == nullptr` → `(a, a, 0.0)`).
- Reduced coarse radius from ~2559u to **223–257u** via seqgroup-0 RLE position scan + double-precision 3D ray-segment slab culling (`2.01×` exact rejects before `R_StudioHull`).
- Added non-mutating historical crouch hull support in `SV_HullForEntity` for knife / `TraceHull` (`physical=1`).
- Added Linux i386 ELF `pt_load_gaps` checker + `.rodata` contiguity guard preventing LLD `--rosegment` 4 KB unmapped holes.
- Added read-only server console telemetry command `sv_sparta_hitbox_status`.

## Dev 3 (`3.15.0.0-sparta-rewind-dev3`)
- Initial historical pose rewind prototype in ReHLDS (`SV_SetupMove` / `SV_Move` / `R_StudioHull`) with 200 ms transitions, bone cache, and stationary GoldClient verification (`sparta_qa_wide`).
