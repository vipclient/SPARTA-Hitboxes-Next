# SPARTA Hitboxes MM

**Counter-Strike 1.6** · Metamod-R · Windows x86 / Linux i386

[**Download 0.8.0-rc6**](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc6/SPARTA_Hitboxes_MM_0.8.0-rc6.zip) · [Source](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc6/SPARTA_Hitboxes_MM_0.8.0-rc6_source.zip) · [Русский](README.md)

When a player reverses a strafe and crouches, the server can still have their legs and torso facing the previous direction. This can change the outcome of a shot near the edge of the player model.

SPARTA Hitboxes MM reconstructs the target's pose from snapshots sent to the shooter and checks the trace against the server model's hitboxes. Spread, damage and wall penetration stay under game control.

## Video comparison

[![Strafing on de_dust2 with the module disabled on the left and enabled on the right](docs/assets/rc6-video.png)](https://youtu.be/-sPexzhMHgM)

[**Watch on YouTube · 42 s · Russian audio**](https://youtu.be/-sPexzhMHgM) · [Download MP4 · 1080p](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc6/SPARTA-Hitboxes-RC6.mp4)

- [0:15](https://youtu.be/-sPexzhMHgM?t=15) — Replay of the third shot. The bot is in a different position in each run.
- [0:23](https://youtu.be/-sPexzhMHgM?t=23) — A separate test with a model whose skeleton and hitboxes were deliberately offset by 80 units.

## Changes since RC5

- Leg orientation follows the displacement between snapshots during strafe reversals.
- Crouching and standing up no longer advance the stride just because the model's origin moves vertically.
- Fixed stride timing when moving backwards and across long gaps between snapshots.
- Animation transitions keep the previous pose until the new sequence starts. A single snapshot is sufficient to advance a jump animation over time.

To upgrade from RC5, stop the server, replace the module and start the server again. The existing configuration works unchanged.

## Installation

Use stock ReHLDS with API 3.15, ReGameDLL_CS with weapon trace flags, and Metamod-R. AMX Mod X and ReAPI are optional.

1. Stop the server and disable other hitbox fixes. Restore stock ReHLDS if migrating from Unified.
2. Copy the `cstrike` directory from the archive's `windows` or `linux` folder into the server root.
3. Add the matching line to `cstrike/addons/metamod/plugins.ini`.

| Platform | Entry |
| --- | --- |
| Windows x86 | `win32 addons/sparta_hitboxes/sparta_hitboxes_mm.dll` |
| Linux i386 | `linux addons/sparta_hitboxes/sparta_hitboxes_mm_i386.so` |

Start the server. Check for `RUN` in `meta list` and `active=1` in `sparta_hb_status`. Historical poses require `sv_unlag 1`.

**Custom models.** The module uses the server's `modelindex`. Per-viewer cosmetic changes alone cannot change server hitboxes.

**AMXX Fun.** With standard hit zones, use `sparta_hb_native_supercede 1` in `server.cfg`. Leave it at `0` if plugins customize zones with `set_user_hitzones`.

[Build instructions](src/metamod/README.md) · [Test results in Russian](docs/VERIFICATION_MM_RU.md) · [Report an issue](https://github.com/vipclient/SPARTA-Hitboxes-Next/issues)
