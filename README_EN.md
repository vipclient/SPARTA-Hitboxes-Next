# SPARTA Hitboxes Next

[SPARTA Hitboxes MM v0.8.0-rc3](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.8.0-rc3) is a single Metamod-R plugin for stock ReHLDS and ReGameDLL_CS. It checks supported weapon traces against server-selected player models and can replay historical poses from the shooter's snapshots. AMX Mod X and ReAPI are optional.

Copy the Windows x86 DLL or the Linux i386 SO into `cstrike/addons/sparta_hitboxes/`, add one platform entry to Metamod's `plugins.ini`, and restart. Hitboxes follow the server's collision model. Client-side or per-viewer visual overrides can show different silhouettes.

On servers that run AMX Mod X Fun with standard hit zones, set `sparta_hb_native_supercede 1` to verify and recalculate an unchanged engine result reported as `MRES_SUPERCEDE`. Keep the default `0` for servers with custom hit-zone rules. `MRES_OVERRIDE` is always respected.

[Install and build](src/metamod/README.md) · [Verification](docs/VERIFICATION_MM_RU.md) · [Russian documentation](README.md)

## Archived release

[Dev 7.1 Unified](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.7.1-dev7.1) used a replacement engine and did not require Metamod. Its [installation guide](docs/INSTALL_RU.md) and [verification notes](docs/VERIFICATION_RU.md) remain available for existing deployments and rollback.
