<div align="center">

# Aionios Native — Xenoblade Chronicles 3 · Nintendo Switch 2 Edition

**Ahead-of-Time (Static) Recompilation for Windows x86-64 · Native Vulkan Renderer**

[![License: GPL-3.0-or-later](https://img.shields.io/badge/License-GPL--3.0--or--later-blue.svg?style=flat-square)](LICENSE)

</div>

---

An ahead-of-time ("static") recompilation of the **Nintendo Switch 2 program of *Xenoblade Chronicles 3 – Nintendo
Switch 2 Edition*** running natively on Windows x86-64 through Vulkan. **No emulator:** the game's ARM64 NSO modules
are lifted to C++, compiled natively, and linked against a Switch OS and NVN/NVN2 runtime layer.

> [!IMPORTANT]
> **This repository contains no game code, game assets, or cryptographic keys, and nothing here decrypts anything.**
> Game-derived builds (`xc3_boot.exe`, the lifted game code) and the translated shader cache are never distributed:
> they are built on your own PC from your own copy of the game.

## Target program

| Field | Detail |
|---|---|
| **Application ID** | `010074F013262000` |
| **Recompiled program** | **Program 1** (`040074F013262001`) · version **3.0.0** · `main` build id `d93b70bcb9347c11c815f29b6f18bda0c4acbef1` |
| **Add-on content** | `010074F013263001` … `3004` (the DLC), `010074F013263009` (the game's data: `bf3.ard`, movies, sound) |

## Status

Early. The game boots, mounts its add-on content, plays the title movie, shows the Extra Content screen and runs the
opening cutscene at 60 fps (measured headless) on the shader cache built from the player's own archives. Gameplay past
the opening cutscene has not been tested yet. Two compute shaders cannot be translated yet (`UNKNOWN_59f`).

## Play

Download the release (`Aionios-Native-v<ver>-Windows-x64.zip`) and either add it to RecompLauncher or run
`Aionios.exe` yourself: pick your own 3.0.0 `.nup`, press Build (about 45 GB of disk; it unpacks the game, lifts and
compiles it with the bundled Zig and translates about 23,000 shaders), then Play. Details: `tools/build/PACKAGE-README.txt`
and [tools/setup/README.md](tools/setup/README.md).

## Build from source

```powershell
pwsh -File third_party\fefw-recomp\tools\textures\scripts\fetch_third_party.ps1   # once
# your own dump: xc3\game\exefs (main, sdk, subsdk0..3, rtld, main.npdm), xc3\game\dlc\<add-on id>\romfs
.\tools\build\build.ps1 -LiftOnly          # lift the seven modules with nxrecomp (third_party\nxrecomp)
.\tools\build\build-release.ps1            # xc3_rt.dll + the Zig-linked xc3_boot.exe -> xc3\build\release
.\tools\run\play.ps1 -Profile xc3dev
```

The shader cache comes from the game's own archives: see [tools/shader/cache/README.md](tools/shader/cache/README.md).
The full build and the release package: [docs/BUILD.md](docs/BUILD.md).

## Repository layout

| Path | Description |
|---|---|
| [`xc3/`](xc3/README.md) | Game-specific code: boot code (`src/`), hook sites (`sites/`), lift configuration (`recomp/`), the DLL build (`release/`) |
| [`launcher/`](launcher/README.md) | `Aionios.exe`, the Windows launcher (`.nup` import, build, play), and `recomplauncher.json` |
| [`third_party/fefw-recomp/`](third_party/fefw-recomp/MODIFICATIONS.md) | Switch OS and NVN → Vulkan runtime (changes listed in `MODIFICATIONS.md`) |
| [`tools/`](tools/README.md) | Build, run, shader, setup and CI tooling |
| [`config/`](config/) | Runtime settings table (`keys.tsv`), install template (`nxrt.ini.in`), dev run profiles |
| [`docs/`](docs/) | Build, environment, architecture and troubleshooting notes |

## Credits and legal notice

* Forked from **[weile10000/xc2-ns2-recomp](https://github.com/weile10000/xc2-ns2-recomp)** (GPL-3.0), the XC2 Switch 2 Edition recomp. See [xc3/PROVENANCE.md](xc3/PROVENANCE.md).
* **[nxrecomp](https://github.com/drakolordx7/nxrecomp)** — static ARM64 → C++ recompiler
* `Goldoire/fefw-recomp` *(upstream removed)* — the Switch runtime and NVN/NVN2 Vulkan replay, vendored at [`third_party/fefw-recomp/`](third_party/fefw-recomp/MODIFICATIONS.md)
* **Ryujinx** (MIT) — the Maxwell shader translator behind `spirv_harness`
* **[seedds/nxnative](https://github.com/seedds/nxnative)** — the Opus HLE path and the XC3 NS2 profile used as a reference
* Vendored libraries: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)

**Licence:** GPL-3.0-or-later ([LICENSE](LICENSE)). No licence here grants any rights to Nintendo's game code or assets.

**Legal notice:** an independent, non-commercial fan project, not affiliated with, sponsored or endorsed by Nintendo
or MONOLITH SOFT. *Xenoblade Chronicles*, *Nintendo Switch* and *Nintendo Switch 2* are trademarks of Nintendo.
