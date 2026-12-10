# SPARTA Hitboxes Next · Unified

Unified is a patched ReHLDS engine for Counter-Strike 1.6 dedicated servers. It combines rule-based player MDL replacement and optional historical hitbox pose replay. Neither feature requires Metamod, AMX Mod X, ReAPI, or a separate skin plugin. ReGameDLL CS remains the game DLL.

Download [Dev 7.1 Unified](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.7.1-dev7.1). Stop your server, back up its engine and replace `swds.dll` on Windows x86 or `engine_i486.so` on Linux i386. The runtime archive contains no skin packs or plugin binaries.

Use `sv_sparta_skin_status` to inspect the optional `cstrike/sparta_hitbox_models.ini` rules. For an eligible stock class, the server advertises and traces the same approved MDL. Keep `cl_minmodels 0` on the client when checking appearance. Rules are loaded per map and are independent of pose replay.

`sv_sparta_hitbox_rewind` defaults to `0`. Enable it with `sv_unlag 1` if desired. Use `sv_sparta_hitbox_status` for diagnostics. Do not combine it with other hitbox fixers. Arbitrary rigs, per-viewer skin plugins, and real match outcomes are not covered by the standalone tests.

[Russian documentation](README.md) · [Install and build guide](docs/INSTALL_RU.md) · [Verification](docs/VERIFICATION_RU.md)
