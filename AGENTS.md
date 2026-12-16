# Working on this repository

A note for whoever is reading the code next — a person, or an assistant with no memory of the last session.
It says what the project is, what must not break, and where to look.

## What this is

Static recompilation of *Xenoblade Chronicles 3 — Nintendo Switch 2 Edition* (3.0.0, program `040074F013262001`) to
native Windows and Vulkan. The game's NSO modules are lifted to C++ by [nxrecomp](https://github.com/drakolordx7/nxrecomp)
and linked against the runtime in `third_party/fefw-recomp`, which replays the game's NVN/NVN2 command stream on
Vulkan. It is not an emulator: there is no interpretation at run time.

The project is a fork of [weile10000/xc2-ns2-recomp](https://github.com/weile10000/xc2-ns2-recomp). XC3's `sdk`,
`subsdk0..3` and `rtld` are byte-identical to XC2 NS2 3.0.1's, so everything that works at that level carries over;
XC3's `main` is stripped (no symbols) and none of XC2's `main` hooks apply to it.

## Ground rules

1. **No game data, ever.** No NSO modules, no romfs, no keys, no lifted C++, no shader cache, and nothing derived
   from the game's own assets. The rule of thumb: *if it cannot be reconstructed without the game files, it does not
   belong here.* `tools/ci/check_invariants.py` checks the obvious cases; `docs/INVARIANTS.md` has the reasoning.
2. **The shader cache is append-only.** `tools/shader/cache/build_cache.py` only adds what is missing. A cache built
   from the archives alone is never complete: some blocks exist in no file (the game builds them at run time) and only
   arrive through `NXRT_NVN_DUMP_MISSING` — translate that folder too.
3. **The game runs in one instance, started by the operator.** Automation must not terminate or restart a game the
   operator started. Reading logs and snapshots at any time is fine.
4. **Absolute paths in scripts and commands.** Several build scripts change directory part-way through.

## Layout

| path | what |
|---|---|
| `xc3\` | the game-specific half: `src` (boot code, `xc3_rt.dll`), `sites`, `recomp` (lift config), `release` (the DLL's CMake project) |
| `tools\` | `build`, `run`, `shader`, `setup`, `mods`, `analysis`, `lifter`, `ci`, `tests` — see [tools/README.md](tools/README.md) |
| `launcher\` | `Aionios.exe` (Tauri) and `recomplauncher.json`, the RecompLauncher manifest |
| `config\` | the settings table (`keys.tsv`), the install template and the dev run profiles |
| `docs\`, `licenses\`, `third_party\` | reference, licences, upstream code |
| `xc3\game\`, `xc3\build\` | git-ignored: your own dump and the build output (junctions to a folder outside the checkout are fine) |

`python tools/ci/check_invariants.py` fails when a new top-level entry appears, so the shape above is a rule.
One-off scripts never go in `tools\`, and build outputs stay out of the checkout.

## Build and run

```powershell
pwsh -File third_party\fefw-recomp\tools\textures\scripts\fetch_third_party.ps1   # once
.\tools\build\build.ps1 -LiftOnly                 # lift xc3\game\exefs into xc3\build\lift
.\tools\build\build-release.ps1                   # xc3_rt.dll + xc3_boot.exe -> xc3\build\release
.\tools\run\play.ps1 -Profile xc3dev              # -Headless -Seconds 60 -Shots 1000:7000:250 for a scripted run
```

`XC2_ENV` (a script that sets up the toolchain), `XC2_PYTHON`, `XC2_ZIG` and `XC2_PRESS` (scripted buttons and
sticks, e.g. `A@40,A@45,LSU@50+10,RSR*0.5@52+3`: name, `@` seconds, `+` seconds held; items overlap) keep their inherited names. A release is `tools\build\make-package.ps1`; see [docs/BUILD.md](docs/BUILD.md).

Status: the game boots, loads a save and plays (field, fights, menus) at 60 fps in scripted headless runs; no complete
playthrough has been verified. The README's Status section says what was checked.

## Where to look

| question | file |
|---|---|
| how the lift, the runtime and the shader pipeline fit together | [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) |
| the screen is wrong, or the driver crashes | [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) |
| the toolchain, and the switches that print diagnostics | [docs/ENVIRONMENT.md](docs/ENVIRONMENT.md) |
| the rules, and why they exist | [docs/INVARIANTS.md](docs/INVARIANTS.md) |
| the shader archives and the cache | [tools/shader/cache/README.md](tools/shader/cache/README.md) |
| the hook sites the lifter uses | [xc3/sites/README.md](xc3/sites/README.md) |
| third-party components and their licences | [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) |

| the setup engine a release runs (`.nup` to playable game) | [tools/setup/README.md](tools/setup/README.md) |
| the full build and the release package | [docs/BUILD.md](docs/BUILD.md) |

`docs/MEDIA.md` describes the film path as it was built and measured for XC2 NS2; the player code it covers lives in
`subsdk0`, which XC3 shares.

## Before you commit

```powershell
python tools/ci/check_links.py          # every relative link resolves
python tools/ci/check_invariants.py     # no private paths, no game data, ASCII build inputs
```

If you change a file under `third_party/fefw-recomp/`, add the change to that directory's `MODIFICATIONS.md` —
GPL-3.0 requires a modification notice.
