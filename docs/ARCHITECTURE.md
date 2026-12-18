# Architecture

How the Switch 2 program of *Xenoblade Chronicles 3 – Nintendo Switch 2 Edition* 3.0.0 becomes a native Windows
program.

```
ExeFS (7 NSO modules) ──nxrecomp lift──▶ C++ ──Zig──▶ xc3_boot.exe (stub + lifted code, no runtime)
                                                            │ imports
runtime (fefw-recomp: kernel, services, NVN/NVN2 → Vulkan)  ▼
  + boot code (xc3/src) ──CMake + clang-cl──▶ xc3_rt.dll (no game code)
        │
        └─ NVN calls ──▶ command replay ──▶ Vulkan ──▶ SPIR-V (translated offline from the game's archives)
```

The two halves never mix: nothing from the game is in the DLL, nothing from the runtime is in the exe. Both carry
the same build stamp, and the stub refuses a DLL from another build. A release ships the DLL and its import library;
the player's PC builds the exe from their own `.nup` (see [tools/setup/README.md](../tools/setup/README.md)).

## The lift

The game's seven NSO modules (`main`, `sdk`, `subsdk0..3`, `rtld`) are translated to C++ ahead of time by
[nxrecomp](https://github.com/drakolordx7/nxrecomp) (ARM64 → C++), with the profile in `xc3/recomp/xc3ns2/config.py`
(module table, load addresses, build ids) and the hook sites in `xc3/sites/`. `sdk`, `subsdk0..3` and `rtld` are
byte-identical to those of the XC2 NS2 3.0.1 program this project was forked from, so the work done at that level
carries over; XC3's `main` is stripped (no symbols) and has no hooks yet.

## The runtime

`third_party/fefw-recomp` (a self-contained vendored fork of the removed `Goldoire/fefw-recomp` Switch runtime, see its
[MODIFICATIONS.md](../third_party/fefw-recomp/MODIFICATIONS.md) and [UPSTREAM.md](../third_party/fefw-recomp/UPSTREAM.md)) provides everything the console would:

- **kernel**: SVCs, memory (the 39-bit address space with the Switch 2 128 GiB alias region), threads, handles.
- **services**: `fsp-srv` (romfs, saves), `am`/`vi` (display), `hid` (input), `aud`/`hwopus`, `aoc`, `time`.
- **NVN / NVN2**: the game's graphics API is **replayed**, not re-implemented. The guest's command stream is
  recorded and executed against Vulkan, with the game's own render passes, barriers and presents preserved.

Its game profile is `runtime/games/xc3ns2`. The game reads its data (`bf3.ard`, movies, sound) from add-on
`010074F013263009`, which the runtime mounts through `aoc`.

## The shaders

The game's NVN2 (Ampere) shaders live in `bf3.ard` and the four DLC archives. `tools/shader/cache` extracts them and
Ryujinx's translator (plus the runtime's own SASS front end) turns them into SPIR-V **offline**, into a cache of
about 23,000 programs keyed by shader hash. About 400 more are built by the game at run time; the runtime dumps them
and has them translated in the background while the game runs; their programs link at the next bind. Only the driver's pipeline compile happens on first use. Formats:
[tools/shader/cache/README.md](../tools/shader/cache/README.md).

## Repository layout

| path | what |
|---|---|
| `xc3/` | the game-specific half: boot code (`src/`), hook sites (`sites/`), lift configuration (`recomp/`), the DLL build (`release/`) |
| `launcher/` | `Aionios.exe` (Tauri) and its settings table |
| `recomplauncher.json` | the RecompLauncher manifest, generated from `launcher/settings.json` |
| `third_party/fefw-recomp/` | the runtime fork (GPL-3.0), see its MODIFICATIONS.md |
| `tools/` | build, run, setup, shader, CI, lifter, mods and analysis tools; see [tools/README.md](../tools/README.md) |
| `config/` | the settings table, the install template and the developer run profile |
| `docs/` | build, environment, architecture, troubleshooting |
