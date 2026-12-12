# SPARTA Hitboxes MM

**Counter-Strike 1.6** · Metamod-R · Windows x86 / Linux i386

[**Download 0.8.0-rc8**](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc8/SPARTA_Hitboxes_MM_0.8.0-rc8.zip) · [Source](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/download/v0.8.0-rc8/SPARTA_Hitboxes_MM_0.8.0-rc8_source.zip) · [Русский](README.md)

When a player reverses a strafe and crouches, the server can still have their legs and torso facing the previous direction. This can change the outcome of a shot near the edge of the player model.

SPARTA Hitboxes MM reconstructs the target's pose from snapshots sent to the shooter and checks the trace against the server model's hitboxes. Spread, damage and wall penetration stay under game control.

## RC8 · Keeping pose and position in sync

With a 96-unit gap between snapshots, ReHLDS could rewind the target to an intermediate position while RC7 used the current animation. RC8 follows the engine threshold. A displacement **greater than 128 units along any one axis** breaks the history.

| Displacement | 64 | 96 | 128 | 129 |
| --- | ---: | ---: | ---: | ---: |
| Intermediate position observed in ReHLDS | Yes | Yes | Yes | No |
| RC7 used pose history | Yes | No | No | No |
| RC8 used pose history | Yes | Yes | Yes | No |

This controlled GoldClient test used gign and six shots per distance. See the [recorded positions and counters](docs/VERIFICATION_MM_RU.md).

RC8 also handles controller wraparound, exact packet timestamps and nearly coincident hitbox surfaces.

## Comparison with Garey 2.0.3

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

Start the server. Check for `RUN` in `meta list` and `active=1` in `sparta_hb_status`. Historical poses require `sv_unlag 1`.

**Custom models.** The module uses the server's `modelindex`. Per-viewer cosmetic changes alone cannot change server hitboxes.

**AMXX Fun.** With standard hit zones, use `sparta_hb_native_supercede 1` in `server.cfg`. Leave it at `0` if plugins customize zones with `set_user_hitzones`.

[Build instructions](src/metamod/README.md) · [Test results in Russian](docs/VERIFICATION_MM_RU.md) · [Report an issue](https://github.com/vipclient/SPARTA-Hitboxes-Next/issues)
