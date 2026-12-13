> [!IMPORTANT]
> This build has not been tested on a PS5. It still displays **1.18.0** internally. Check for **Playden 0.13.0** in Vapor to identify this release. The custom CS2 and Blender runtime overrides are absent, so preparation or launch may fail. If you rely on either app, stay on [v1.18.0](https://github.com/KPKev/WinBrew-11/releases/tag/v1.18.0).

## What's new

WinBrew 11 now bundles the desktop, Vapor with Playden 0.13.0, and WinBrew runtime kit 0.28 in one portable **PPSA77382** folder. Settings and games are designed to move with the folder. Kit 0.28 retains its 0.11.0 upstream metadata. Compatibility with the new backend remains unverified.

## Download and setup

1. Download **[WinBrew-11-v1.19.0.zip](https://github.com/KPKev/WinBrew-11/releases/download/v1.19.0/WinBrew-11-v1.19.0.zip)** and compare its SHA-256 with SHA256SUMS.txt. The runtime is included. Use a manual installation for this release.
2. Back up your entire existing installation, including saves and user data, outside the app folder. Keep the backup until you have confirmed your library and saves are intact.
3. Extract into an empty staging directory with a tool that preserves Unix permissions. Keep PPSA77382 and runtime/base-kit together. The archive contains no games or user data. Avoid deleting your previous installation or merging folders while WinBrew is running.

## Verification and source

All 3,741 app files and 4,366 runtime files matched their inventories. Console startup, library restoration, game launches, moving the app and rollback remain unverified. For reports, include your firmware, installation method and backend version. Remove account details from logs.

The WinBrew and modified Playden source snapshots are attached separately. The source archives require external dependencies. Historical build instructions and title metadata in the source tree refer to previous builds.
