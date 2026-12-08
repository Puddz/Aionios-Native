# Contributing

## Reporting a problem

Open an issue with:

- the build you ran (the release tag or the commit),
- your GPU, driver and Windows version,
- the log of the run (a release writes it to `recompdata\logs\`, `tools\run\play.ps1` to `work\logs-xc3\`; one
  timestamped file per launch),
- and, if the problem is visual, the area of the game and what you expected to see.

If you can, say whether the problem also happens with `[dlss] upscaler = taau` and with
`[gfx] window_width/height` set to 1280x720 — that separates renderer problems from upscaler problems.

## Building

See [docs/BUILD.md](docs/BUILD.md). In short: a Windows toolchain (MSVC + LLVM clang-cl, CMake, Ninja, Zig,
.NET SDK, Vulkan SDK, Python 3.12, vcpkg), your own game dump in `xc3/game/`, then

```powershell
.\tools\build\build.ps1 -LiftOnly          # lift the seven modules
.\tools\build\build-release.ps1            # xc3_rt.dll + the Zig-linked xc3_boot.exe (the split a release ships)
```

## Before you open a pull request

- Read [docs/INVARIANTS.md](docs/INVARIANTS.md) — the three rules above all else.
- Keep the guest data out of the diff. Nothing under `xc3/game/` or `xc3/build/` may be committed.
- If you change a file under `third_party/fefw-recomp/`, add the change to that directory's
  `MODIFICATIONS.md` (GPL-3.0 requires a modification notice).
- If you add or change runtime config keys (`config_get_*`), F1 settings (`play_config.cpp`), or `config/nxrt.ini.in`,
  update `config/keys.tsv`, regenerate `third_party/fefw-recomp/runtime/docs/CONFIG.md` with
  `python tools/ci/config_table.py --emit`, and run the local CI checks (`check_invariants.py`, `check_links.py`, `config_table.py --check`, `check_play_settings.py`,
  `check_install_template.py`, plus `python -m unittest discover -s tools/tests -p "test_*.py" -v`).
- For pre-release versions (`0.x`), tag releases as **pre-release** and publish a `SHA256SUMS` table for all attached
  zip/tarball assets alongside the release notes.
- Say which build you tested on, and what you measured. Numbers with a scene and a build are worth more than
  "it feels faster".

## Optional and experimental features

Anything that changes game state or stock behaviour (rather than only reading it) is welcome under four rules:

- **Default OFF**: stock input, HUD and save I/O are untouched when it is off.
- **Self-contained**: its own files under `xc3/src/`, with a single minimal entry point in `xc3/src/xc3_boot.cpp`.
- **Keep the launcher thin**: live toggles go in the in-game F1 overlay, not in `launcher/`, and nothing
  game-specific is hardcoded into `third_party/fefw-recomp/`.
- **Unit-tested pure logic**: decision/state logic in a runtime-independent header, covered by host tests.

## AI assistance

The maintainer works with an AI pair-programmer (credited in the README). Issues and pull requests may be
answered with its help; every reply is reviewed before it is posted, and the maintainer stands behind its content.

## Licence

The project is **GPL-3.0-or-later**; by contributing you agree to license your work under the same terms.
Third-party components keep their own licences — see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and
`third_party/fefw-recomp/MODIFICATIONS.md`.
