# SPARTA Hitboxes MM

**Counter-Strike 1.6** · Metamod-R · Windows x86 / Linux i386

> **Test build 0.8.0-rc12d-dev**
>
> The target's legs and torso now follow the frames rendered by the shooter's client, which matters after strafing and turning. [Download RC12d-dev](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc12d-dev/SPARTA_Hitboxes_MM_0.8.0-rc12d-dev.zip) · [Test results and limits (Russian)](docs/VERIFICATION_RC12D_DEV_RU.md). The downloads below are for RC10.

[**Download 0.8.0-rc10**](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc10/SPARTA_Hitboxes_MM_0.8.0-rc10.zip) · [Source](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc10/SPARTA_Hitboxes_MM_0.8.0-rc10_source.zip) · [Русский](README.md)

**RC10 · Hit registration and compatibility**

Single-frame gait clips now follow the direction of a strafe reversal. SPARTA discards stale geometry when a collision hook changes the target pose, preserves detected edits to `TraceLine` and pauses correction if HitBox Fix 2.0.3 is enabled. Model names with internal dots are supported.

[RC10 hit group checks](docs/VERIFICATION_RC10_RU.md) · [Compatibility and limits](docs/COMPAT_RC10_RU.md) · [Two-target test](docs/TRACE_RC10_RU.md) (in Russian)

When a player reverses a strafe and crouches, the server can still have their legs and torso facing the previous direction. This can change the outcome of a shot near the edge of the player model.

SPARTA Hitboxes MM reconstructs the target's pose from snapshots sent to the shooter and checks the trace against the server model's hitboxes. Spread, damage and wall penetration stay under game control.

## RC9 archive · Spawn and the first step

An idle player could appear with the previous spectator camera angle in the first packet. RC8 could also interpret the change between two nearby spawn points as a step. RC9 starts body rotation from the spawn angle and discards hit-test poses from the previous life.

[![Head coverage after turning in place](docs/assets/rc9.png)](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc9/SPARTA-RC9.html)

Two local clients, `urban`, 800 × 600. The table shows the distance in pixels between the visible client head region and the projection of the server head hit group. Smaller values indicate closer alignment.

| Sample | Stock | Garey 2.0.3 | RC8 | RC9 |
| --- | ---: | ---: | ---: | ---: |
| Before moving | 1.5 | 1.6 | 19.1 | **2.5** |
| After turning in place | 2.5 | 22.5 | 22.3 | **2.7** |
| After a short step | 1.2 | 1.6 | 3.2 | **3.5** |

The stock server also did well in this particular scenario. The runs used the same sequence of actions. Exact animation times and network delivery varied. These figures do not establish a general accuracy ranking.

[Download the interactive report](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc9/SPARTA-RC9.html) · [Movement, custom model tests and limitations in Russian](docs/VERIFICATION_RC9_RU.md)

Open the downloaded HTML in a browser to inspect all 152 samples offline.

## Video archive · RC8 and Garey 2.0.3

[![Identical 27-ray grid in three runs](docs/assets/rc8.png)](https://youtu.be/f2N-5sQtAcA)

[Watch the 28-second comparison](https://youtu.be/f2N-5sQtAcA) · [Trace log](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc8/27-rays.json)

With urban held in one pose, the two modules agreed on 22 of 27 identical rays. Three rays differed on hit versus miss, two on the hitgroup. This test has no independent ground truth for those five rays and cannot establish accuracy on moving targets.

## RC7 video · Short animation loops

Two snapshots can show the same frame even if the player model completed an animation cycle between them. RC7 checks the elapsed time, rate and endpoint phases to reconstruct the missing motion.

[![RC6 and RC7 compared against the same reference pose](docs/assets/rc7.jpg)](https://youtu.be/wcNBpreqcFo)

[Watch the test](https://youtu.be/wcNBpreqcFo) · [Method and results in Russian](docs/VERIFICATION_MM_RU.md)

The opening clips show separate runs of Garey and SPARTA. At 0:19, RC6 and RC7 are tested on identical rays. RC7 matched direct sampling on all 502,152 rays in this synthetic test. Match accuracy was not measured.

Stop the server, replace the module for your OS and restart. Existing settings still work.

## Installation

Use stock ReHLDS with API 3.15, ReGameDLL_CS with weapon trace flags, and Metamod-R. AMX Mod X and ReAPI are optional.

1. Stop the server and disable other hitbox fixes. Restore stock ReHLDS if migrating from Unified.
2. Copy the `cstrike` directory from the archive's `windows` or `linux` folder into the server root.
3. Add the matching line to `cstrike/addons/metamod/plugins.ini`.

| Platform | Entry |
| --- | --- |
| Windows x86 | `win32 addons/sparta_hitboxes/sparta_hitboxes_mm.dll` |
| Linux i386 | `linux addons/sparta_hitboxes/sparta_hitboxes_mm_i386.so` |

Start the server. Check for `RUN` in `meta list` and `0.8.0-rc10 active=1` in `sparta_hb_status`. Historical poses require `sv_unlag 1`.

**Custom models.** The module uses the server's `modelindex`. Per-viewer cosmetic changes alone cannot change server hitboxes.

**Zombie Plague and CSO.** Model support and attack support are separate. Ordinary unmarked plugin traces are left alone. The fallback for a missing flag is limited to a matching initial ray inside `FireBullets*`. Knife lines are limited to 96 game units. Knife hulls require a marked `head_hull`. The module does not intercept `TraceModel`.

**AMXX Fun.** With standard hit zones, use `sparta_hb_native_supercede 1` in `server.cfg`. Leave it at `0` if plugins customize zones with `set_user_hitzones`.

[Build instructions](src/metamod/README.md) · [Test results in Russian](docs/VERIFICATION_MM_RU.md) · [Report an issue](https://github.com/vipclient/SPARTA-Hitboxes-Next/issues)
