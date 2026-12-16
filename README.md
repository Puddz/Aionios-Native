<div align="center">

# Aionios Native — Xenoblade Chronicles 3 · Nintendo Switch 2 Edition

**Ahead-of-Time (Static) Recompilation for Windows x86-64 · Native Vulkan Renderer**

[![License: GPL-3.0-or-later](https://img.shields.io/badge/License-GPL--3.0--or--later-blue.svg?style=flat-square)](LICENSE)

</div>

---

*Xenoblade Chronicles 3 – Nintendo Switch 2 Edition*, recompiled to run natively on Windows through Vulkan. **It is
not an emulator:** the game's ARM64 program is translated to C++ ahead of time, compiled for your PC, and linked
against a runtime that stands in for the Switch's system software and replays its NVN graphics commands on Vulkan.

> [!IMPORTANT]
> **This repository and its releases contain no game code, game assets or keys, and nothing here decrypts anything.**
> You need your own copy of the game. The playable program and the shader cache are built on your own PC from that
> copy and are never distributed.

## How to play

**You need**

- your own copy of *Xenoblade Chronicles 3 – Nintendo Switch 2 Edition*, version **3.0.0**, as one `.nup` file
  (the dump includes the add-on content, which holds most of the game's data; about 32 GB);
- Windows 10 or 11 (64-bit), a graphics card with Vulkan 1.3 and current drivers, 16 GB of RAM (24 GB or more is
  better), and about 45 GB of free disk space;
- an internet connection for the first build: it downloads the Zig compiler the game is compiled with (about
  100 MB, from ziglang.org).

**Steps**

1. Download `Aionios-Native-v<version>-Windows-x64.zip` from the releases and unpack it where the 45 GB are free.
2. Run `Aionios.exe`, choose your `.nup` and press **Build**. The first build unpacks the game, translates and
   compiles it with the bundled compiler and translates about 23,000 shaders. This is the long part; if you close
   it, the next Build continues where it stopped.
3. Press **Play**. In game, **F1** opens the overlay (window size, HDR, controls).

With [RecompLauncher](https://github.com/elripalda/RecompLauncher), add the game, pick your `.nup` when asked and
press Play: it runs the same setup for you.

The first minutes in a new area can stutter while the game meets shaders it builds at run time. They are translated
in the background while you play (what they draw appears about a second later) and kept, so the next session is smooth. Saves are in `recompdata\save`, logs in `recompdata\logs`. More:
[`tools/build/PACKAGE-README.txt`](tools/build/PACKAGE-README.txt) and [docs/SETTINGS.md](docs/SETTINGS.md).

## Status

A test build. What has been checked, mostly by scripted runs that press buttons, take screenshots and read the log:

- The game boots, plays its title film, reaches the title screen and loads a save.
- The field and the pause menu draw the same at 1920 x 1080, 2560 x 1440 and 3840 x 2160.
- Fights run: the Heroes' Vault's missions, which are fights from start to result screen, were played by script.
- 60 fps is the baseline; higher frame rates are an option, with animation speed kept right.
- About eleven hours of scripted play in the Heroes' Vault ran without a crash.

What has not been checked: **nobody has verified a complete playthrough**, so expect problems in places the tests
never reached. Two of the game's compute shaders cannot be translated yet. Bug reports are welcome: the launcher's
**Make a bug report** button collects what is needed into one zip.

## Features

- **Launcher** (`Aionios.exe`): builds the game from your `.nup`, then starts it. One screen for setup, settings,
  saves, mods and bug reports.
- **Display:** window mode and monitor, resolution up to 4K, frame-rate limit above 60 fps, field of view,
  16:10, 21:9 and 32:9 with the HUD kept in shape, HDR, V-sync.
- **Graphics:** render quality, the game's own upscaler or NVIDIA DLSS/DLAA with optional frame generation
  (NVIDIA's files are downloaded on request from NVIDIA's own release, never shipped here), texture filtering,
  low-latency mode.
- **Audio and controller:** volume, output device and speaker layout; rumble, dead zones and Nintendo or Xbox
  button layout. Switch, Xbox and PlayStation icons can follow the active controller.
  HD Rumble through [RenHDrum](https://github.com/trzz1214/RenHDrum) on the controllers it supports
  (DualSense, Switch Pro, Xbox and others); nobody has checked it by feel on a real controller yet.
- **Saves and mods:** import a save from your Switch; mods are folders in `recompdata\mods`, laid over the game's
  files.
- **Heroes' Vault (standalone):** the Switch 2 Edition's mission mode started on its own, with a separate save that
  never touches the main game. It is hidden until you switch it on in the launcher's advanced settings, and no
  person has play-tested it yet. See [docs/HEROES_VAULT.md](docs/HEROES_VAULT.md).

Every setting is listed in [docs/SETTINGS.md](docs/SETTINGS.md).

## Target program

| Field | Detail |
|---|---|
| **Application ID** | `010074F013262000` |
| **Recompiled program** | **Program 1** (`040074F013262001`) · version **3.0.0** · `main` build id `d93b70bcb9347c11c815f29b6f18bda0c4acbef1` |
| **Add-on content** | `010074F013263001` … `3004` (the DLC), `010074F013263009` (the game's data: `bf3.ard`, movies, sound) |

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
* **[RenHDrum](https://github.com/trzz1214/RenHDrum)** (Three-Dola, MIT OR Apache-2.0) — HD Rumble on real controllers
* **[seedds/nxnative](https://github.com/seedds/nxnative)** — the Opus HLE path and the XC3 NS2 profile used as a reference
* Vendored libraries: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)

**Licence:** GPL-3.0-or-later ([LICENSE](LICENSE)). No licence here grants any rights to Nintendo's game code or assets.

**Legal notice:** an independent, non-commercial fan project, not affiliated with, sponsored or endorsed by Nintendo
or MONOLITH SOFT. *Xenoblade Chronicles*, *Nintendo Switch* and *Nintendo Switch 2* are trademarks of Nintendo.
