# SPARTA Hitboxes Next

[SPARTA Hitboxes MM v0.8.0-rc2](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.8.0-rc2) is a single Metamod-R plugin for stock ReHLDS and ReGameDLL_CS. It checks supported weapon traces against server-selected player models and can replay historical poses from the shooter's snapshots. It does not require an engine replacement, runtime detours, AMX Mod X, or ReAPI.

Copy the Windows x86 DLL or the Linux i386 SO into `cstrike/addons/sparta_hitboxes/`, add one platform entry to Metamod's `plugins.ini`, and restart. The module does not assign skins or guarantee alignment for client-side or per-viewer visual overrides. It does not recalculate a trace when the Metamod chain reports `MRES_OVERRIDE` or `MRES_SUPERCEDE`.

[Install and build](src/metamod/README.md) · [Verification](docs/VERIFICATION_MM_RU.md) · [Russian documentation](README.md)

## Archived release

[Dev 7.1 Unified](https://github.com/vipclient/SPARTA-Hitboxes-Next/releases/tag/v0.7.1-dev7.1) used a replacement engine and did not require Metamod. Its [installation guide](docs/INSTALL_RU.md) and [verification notes](docs/VERIFICATION_RU.md) remain available for existing deployments and rollback.
