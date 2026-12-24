# xc3 — Xenoblade Chronicles 3 (Nintendo Switch 2 Edition), the game-specific half

This directory holds everything specific to *Xenoblade Chronicles 3 – Nintendo Switch 2 Edition* 3.0.0
(program `040074F013262001`, application `010074F013262000`): the boot code, the module table and the lift
configuration. The build, run and shader scripts live in `../tools/`, the runtime in `../third_party/fefw-recomp`
(its game profile is `runtime/games/xc3ns2`), and the recompiler in `../third_party/nxrecomp` (downloaded, not vendored).

## Build

```powershell
# lift the seven 3.0.0 modules (from the checkout root)
.\tools\build\build.ps1 -LiftOnly

# link the release split: xc3_rt.dll + the Zig-linked xc3_boot.exe
.\tools\build\build-release.ps1
```

## Layout

| path | what |
|---|---|
| `src/` | boot code (`xc3_boot.cpp`, built into `xc3_rt.dll`), the Opus and `nn::audio` shims, the exe half (`xc3_stub.cpp`, `xc3_modules.h`, its icon `xc3_boot.res`), and the lift smoke test (`stub_main.cpp`, `rt_stub.cpp`) |
| `sites/` | hook site tables for the lifter (`sites-sdk.txt`, `sites-rtld.txt`) |
| `release/` | the CMake project and `.def` exports for `xc3_rt.dll` |
| `recomp/xc3ns2/config.py` | the module table and build ids the lifter reads |
| `build/`, `game/` | git-ignored: build output, and your own dump (`game/exefs`, `game/romfs`, `game/dlc`) |

## Input

The ExeFS of the 3.0.0 program from your own dump (`main`, `sdk`, `subsdk0..3`, `rtld`, `main.npdm`) in
`game/exefs/`, and the add-on content folders in `game/dlc/<add-on id>/romfs` — the game's data (`bf3.ard`, movies,
sound) is in add-on `010074F013263009`. Nothing from the game is committed.

## Licence

GPL-3.0-or-later; see `LICENSE` and `PROVENANCE.md`.
