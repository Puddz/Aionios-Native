# tools/

Everything here works on the player's own files and writes nothing derived from the game into the repository.

## build/

| file | what |
|---|---|
| `build.ps1` | lift the seven ExeFS modules with nxrecomp (`-LiftOnly` is the normal use); copies `xc3/recomp/xc3ns2/config.py` into `third_party/nxrecomp` first |
| `build-release.ps1` | `xc3_rt.dll` (CMake + clang-cl) and `xc3_boot.exe` (the lift compiled and linked by Zig) into `xc3\build\release` |
| `guest-symbols.ps1` | the lift's dynsym names as `xc3_boot.names`, so thread dumps show names instead of `f_<VA>` |
| `make-package.ps1`, `PACKAGE-README.txt` | the portable release (Aionios.exe, the engine, the runtime, the bundled tools) and its zip |
| `build-launcher.ps1` | builds `Aionios.exe` for a release (page embedded, builder folders stripped) |
| `gen_launcher_manifest.py` | writes the `config`, `groups` and `settings` blocks of `recomplauncher.json` from `launcher/settings.json` (`--check` fails when the manifest is stale; `make-package.ps1` runs it) |
| `check_package_private.py` | refuses a package that carries the builder's user name, profile folder, checkout path or e-mail |

## run/

| file | what |
|---|---|
| `play.ps1` | start the game from a profile in `config/profiles` (`-Headless`, `-Seconds`, `-Shots`, `-Dump`) |
| `route.ps1` | record and replay the input of a run (`XC2_ROUTE_OUT` / `XC2_ROUTE`) |
| `prefill.ps1`, `fill-cache.ps1` | fill the shader cache from a headless run |
| `report.ps1`, `../report.py` | collect a bug report (logs, build stamps, settings) |
| `build-stamp.ps1` | which build an exe is |
| `capture_window.ps1`, `capture_win2.ps1` | capture the game window without focus |
| `play.cmd` | double-click shim over `play.ps1` (profile `xc3dev`) |

## shader/

`cache/` builds the shader cache from the game's own archives (`bf3.ard` and the DLC archives); its
[README](shader/cache/README.md) has the formats and the numbers. `spv_rename.py` and `patch_ds_samplers.py` are
inherited helpers for the cache.

## setup/

The setup engine the launcher runs (`.nup` import, lift, link, shaders) and its environment checks.

## mods/

Archive tools (`.arh`/`.ard` index and packing) and the ExeFS patcher the launcher's mod page uses.

## analysis/

| file | what |
|---|---|
| `nup_extract.py` | unpack a `.nup` dump |
| `symat.py` | name a guest address from the dump's dynsym |
| `vk_entry_map.py` | map Vulkan entry points (used by the CI tests) |

## lifter/

Patches this project applies to the downloaded nxrecomp (`apply-patches.ps1`).

## ci/ and tests/

The checks CI runs (`check_invariants.py`, `check_links.py`, ...) and the Python unit tests of the tools.

`tests/settings_smoke.py` tests a launcher option in a real run: it sets options through `Aionios.exe --set`, starts the
game from an install for a given time, checks `nxrt.log` for the lines you expect (and for traps), then puts the
settings files back. Example:

```powershell
python tools/tests/settings_smoke.py --install <install folder> --set fps_limit=30 --expect "frame cap 30"
```

`tests/render_bench.py` measures the render thread's CPU time per frame in the field with the same machinery, and can
write pictures of fixed frames to compare two builds (`docs/BUILD.md`, "profile-guided build"):

```powershell
python tools/tests/render_bench.py --install <install folder> --runs 3 --target 5.0
```
