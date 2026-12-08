# Provenance and licences

The project is **GPL-3.0-or-later**. It is a fork of
[weile10000/xc2-ns2-recomp](https://github.com/weile10000/xc2-ns2-recomp) (the XC2 Switch 2 Edition recomp, GPL-3.0),
cut down to Xenoblade Chronicles 3. Upstream code it uses:

| project | used for | licence | version / snapshot |
|---|---|---|---|
| [weile10000/xc2-ns2-recomp](https://github.com/weile10000/xc2-ns2-recomp) | the fork base: build/run/shader tooling, the boot code `src/xc3_boot.cpp` derives from (`xc2/src/xc2_boot.cpp`) | GPL-3.0-or-later | `main` at `b67ead4` |
| [drakolordx7/nxrecomp](https://github.com/drakolordx7/nxrecomp) | the AArch64 → C++ static recompiler | GPL-3.0-or-later | downloaded to `third_party/nxrecomp` (git-ignored) |
| `Goldoire/fefw-recomp` *(upstream removed / 404)* | the runtime (kernel/SVCs, IPC services, NVN2 → Vulkan, diagnostics) | GPL-3.0-or-later | vendored at `third_party/fefw-recomp` through xc2-ns2-recomp; **changes are listed in `third_party/fefw-recomp/MODIFICATIONS.md`** |
| [seedds/nxnative](https://github.com/seedds/nxnative) | the Opus HLE path: `dm/host/hle_codec.c` → `src/x2_opus301.cpp` (via xc2-ns2-recomp) | MIT (see `LICENSE.nxnative.MIT`) | |

`fefw-recomp` is itself built on nxrecomp; its `recomp/THIRD_PARTY.md` records the finer sources. This project
inherits those notices through the fork and **removes no copyright header**.

## Game data

- This repository contains no game code, no keys and no assets. The ExeFS, RomFS and add-on content come from the
  user's own dump and sit in `xc3/game/` (git-ignored).
- The lifted C++ and the translated shader cache are derived from the game and are likewise never committed.
- Only sources and build scripts are distributed.

## What this project adds

- the XC3 game profile (`third_party/fefw-recomp/runtime/games/xc3ns2`) and lift configuration (`xc3/recomp/xc3ns2/config.py`);
- the XC3 changes to the boot code, the shader-archive tools (zstd records, variable control sections, `.wipac`) and
  the build scripts.
