# Building

Windows x86-64 only. A build has two halves that never mix: `xc3_rt.dll` (the runtime and the boot code, no game
code) and `xc3_boot.exe` (a stub plus the C++ lifted from your own dump, compiled and linked by Zig). This is the
same split a release ships and that the setup engine builds on a player's PC.

The toolchain in detail is in [ENVIRONMENT.md](ENVIRONMENT.md); the short path is in [QUICKSTART.md](QUICKSTART.md).
A player does not need any of this: see [Releases](#6-releases).

## 1. Toolchain

| what | version used here | why |
|---|---|---|
| Visual Studio Build Tools (MSVC + Windows SDK) | 2022+, MSVC 14.44, SDK 10.0.26100 | clang-cl takes its headers and import libraries |
| LLVM | 23.1.5 | `clang-cl` for `xc3_rt.dll`, `llvm-lib`, `llvm-objdump` |
| CMake + Ninja | 3.25+ | the `xc3_rt.dll` build (`xc3/release`) |
| Zig | the bundled one, or on `PATH` | compiles the lift and links `xc3_boot.exe` |
| .NET SDK | 10 | the shader harness (Ryujinx's translator) |
| Vulkan SDK | 1.4.363+ | `spirv-val` and the other SPIR-V tools |
| Python | 3.12, with `lz4`, `capstone`, `zstandard` | the lifter (`third_party/nxrecomp`) and the shader tools |
| vcpkg | `libvpx:x64-windows-static`, `libvorbis:x64-windows-static` | the runtime's VP9/VP8 decoders and the film audio track |
| Git | any | |
| PowerShell | **7+** (`pwsh`) | the scripts use `ForEach-Object -Parallel`, which Windows PowerShell 5.1 does not have |

Either put the tools on `PATH`, or set **`XC2_ENV`** to a PowerShell script that does; the build scripts dot-source it.
**`XC2_PYTHON`** names the interpreter if `python` on `PATH` is not the one with the lifter's packages, and
**`XC2_ZIG`** names `zig.exe`. The variables keep the names inherited from the XC2 project.

```powershell
$env:XC2_ENV    = 'C:\path\to\toolchain\env.ps1'
$env:XC2_PYTHON = 'C:\path\to\python.exe'
```

## 2. Sources that are not checked in

| what | how |
|---|---|
| `third_party/nxrecomp` (the recompiler) | from the repository root, unpack [nxrecomp-e7a5a54-xc2.tar.gz](https://github.com/weile10000/xc2-ns2-recomp/releases/download/v0.1.0/nxrecomp-e7a5a54-xc2.tar.gz) so that `third_party/nxrecomp/` appears (sha256 `6b140959ada4d74b1843783736569db03ab307d8b84fb376da9c77cdc0729419`, pinned in `tools/setup/deps.lock.json`) |
| the runtime's libraries (SDL3, Vulkan-Headers, volk, VMA, ImGui, zstd, dav1d) | fetched by CMake's `FetchContent` on the first configure |
| the ASTC transcoder sources | `pwsh -File third_party\fefw-recomp\tools\textures\scripts\fetch_third_party.ps1` (once) |
| Ryujinx's shader translator | `pwsh -File third_party\fefw-recomp\tools\shaders\scripts\setup_ryujinx.ps1` (once); `build-release.ps1` then publishes the harness |

**Do not `git clone` the recompiler.** The upstream repository rewrote its history on 2026-11-16: the commit this
build needs (`e7a5a54`) is no longer fetchable and the current default branch has a different layout. The release
asset above, published by the XC2 project this one is forked from, is that exact commit plus the recompiler patches
(see [tools/lifter/README.md](../tools/lifter/README.md)). It carries no XC3 profile: `build.ps1` copies
`xc3/recomp/xc3ns2/config.py` into it before every lift, so `--game xc3ns2` finds it.

## 3. Your game files

Nothing is downloaded by this repository. The developer profile reads your own unpacked copy of the 3.0.0 game:

```
xc3\game\exefs\                  main, sdk, subsdk0..3, rtld, main.npdm   (Program 1, 040074F013262001)
xc3\game\romfs\                  the program's own romfs (it holds only dummy.bin)
xc3\game\dlc\<add-on id>\romfs\  the add-on content; 010074F013263009 holds bf3.ard, bf3.arh, movie/, sound/
```

`xc3\game` and `xc3\build` are git-ignored; making them junctions to folders outside the checkout is fine. The
simplest way to get this layout is the setup engine itself: `tools\setup\xc3_setup.py prepare` unpacks the `.nup`
into `<data>\cache\game\{exefs,romfs,dlc\<id>\romfs}`, which is exactly the tree above (see
[tools/setup/README.md](../tools/setup/README.md)). `tools\analysis\nup_extract.py` (`--list`, `--verify`,
`--pkg N --out DIR`) unpacks single packages by hand.

## 4. Build

### 4.1 lift

```powershell
.\tools\build\build.ps1 -LiftOnly
```

Lifts the seven modules of `xc3\game\exefs` (override with `-Exefs`) into `xc3\build\lift`, with the hook sites in
`xc3\sites\sites-<module>.txt`; a `xc3\build\sites-<module>.txt` takes precedence (see
[xc3/sites/README.md](../xc3/sites/README.md)). `-Modules`, `-LiftDir`, `-ObjDir` and `-LibDir` change what is lifted
and where. It also writes the guest-name sidecar (`guest-symbols.names`), so thread dumps show names instead of
`f_<VA>`.

`-LiftOnly` is the normal use: the next step compiles the lift itself, so the clang-cl objects and the stub link this
script would otherwise produce are not used.

### 4.2 the release split

```powershell
.\tools\build\build-release.ps1
```

Writes `xc3\build\release\`:

- `dll\xc3_rt.dll` (CMake + clang-cl, project `xc3/release`) with its import library and `xc3_rt.map` (its linker map,
  the only table that names a frame inside the DLL in a crash report);
- `xc3_boot.exe` (Zig: the stub plus every lifted translation unit), `xc3_boot.names`;
- without `-SkipPython`, `tools\python`: an embeddable Python with `capstone`, `lz4`, `zstandard` and nxrecomp inside,
  which a release ships;
- without `-SkipHarness`, the self-contained shader harness in
  `third_party\fefw-recomp\tools\shaders\build\publish\win-x64`.

`-SkipDll` / `-SkipExe` rebuild one half, `-Cpu fma|compat` picks the code generation (`auto` reads the processor),
`-Zig` and `-Jobs` override the defaults. Both halves carry the same build stamp, and the stub refuses to start
against a DLL from another build.

The lifted code is compiled against the helper headers in `third_party/fefw-recomp/recomp/include`, here and in the
package (`engine\include`), not against the older copy inside `third_party/nxrecomp`. A change to one of them makes every
player's PC compile the whole game once more after the update (721 files, about four minutes on an eight-core processor),
and a change to the recompiler makes it translate every module again first.

A few functions of the game are replaced by hand-written code in `xc3/src/xc3_query.h`, `xc3_vector.h` and
`xc3_occlusion.h`, compiled into the unit that holds the original (`UNIT_FLAGS` and `UNIT_CALLS` in
`tools/setup/xc3_setup.py`). With `XC3_CHECK` defined (`#define XC3_CHECK` at the top of `xc3_occlusion.h` in a test
copy), its two tests also run the original for every call and write the number of calls and of differing answers to the
file named by the environment variable `XC3_CHECK_FILE`.

Two libraries come from outside the tree and are linked into the runtime: **libvpx** (BSD-3, VP9/VP8) and
**libvorbis** + **ogg** (BSD-3, the film player's audio track). `runtime/cmake/media_deps.cmake` is the one place that
looks for them: `VCPKG_ROOT`, the usual vcpkg roots, or an explicit `NXRT_LIBVPX_ROOT` / `NXRT_VORBIS_ROOT`. Never add
a literal install path to a CMakeLists. A runtime without libvpx leaves VP9 movies out; **a runtime without libvorbis
is worse than silent**: the film's audio track never reports end of stream, so an inserted film never finishes and the
scene forces its hand-back about 35 s later. `xc3/release` refuses to configure without it; pass
`-DNXRT_ALLOW_NO_VORBIS=ON` only for a deliberately silent test build. The release build fetches a SHA-256 pinned FFmpeg-Builds archive for its headers, cached in
`tools/ffmpeg` in the build output. The release ZIP contains no FFmpeg DLLs. Hardware video decoding is off by default.
When enabled, Play downloads the 78 MiB archive, verifies its checksum and extracts three verified libraries and the
licence to `recompdata/cache/ffmpeg`. Subsequent launches verify the local DLLs offline. If the download or hardware
decoder fails, the game uses its CPU decoders.

### 4.3 profile-guided build

`xc3_rt.dll` is linked with ThinLTO and, when `xc3/release/pgo/xc3_rt.profdata` is there and the compiler can read it,
optimised with that profile (`XC3_PGO=auto`, the default; the configure step prints `xc3 PGO: ...`). The profile is a
table of how often this project's own functions and branches ran in the field. It holds nothing of the game. The
render thread replays about 2,100 draws a frame through code with no single hot spot, and the profile is worth about
0.4 ms of its 5.3 ms a frame.

A profile made from older sources still works: a function that changed since is compiled without one. Make a new one
after a larger change to `runtime/src/gfx/nvn`, or after moving to a newer LLVM major version (an older LLVM cannot
read a newer profile; `xc3_rt.profdata.llvm` holds the version that wrote it):

```powershell
cmake xc3\build\release\dll -DXC3_PGO=generate          # an instrumented DLL, about three times slower
.\tools\build\build-release.ps1 -SkipExe -SkipHarness -SkipPython
# copy xc3_rt.dll into an install (runtime\ and recompdata\bin\), then a run in the field:
python tools\tests\render_bench.py --install <install folder> --seconds 150 --after 100 --env LLVM_PROFILE_FILE=<folder>\xc3.profraw
llvm-profdata merge --sparse -o xc3\release\pgo\xc3_rt.profdata <folder>\xc3.profraw
cmake xc3\build\release\dll -DXC3_PGO=auto
.\tools\build\build-release.ps1 -SkipExe -SkipHarness -SkipPython
```

The instrumented DLL writes its counters every ten seconds, because a scripted run is ended, not closed.
`-DXC3_PGO=off` and `-DXC3_LTO=OFF` build without either.

`tools/tests/render_bench.py` measures the result: it starts an install headless at 2560x1440 with DLSS Balanced and
a 144 fps cap, loads the newest save and reports the `replay` time of the `hitch: per frame` log line, the render
thread's CPU time per frame. In Everblight Plain (the save of a bug report, `xc3_setup.py load-report`) on a
Ryzen 7 7800X3D with an RTX 4090 it read 6.6 ms before v0.1.11 and 4.8 ms with it. On a Core Ultra 9 285HX with an
RTX 5070 Ti in an external enclosure it read 8.6 to 9.1 ms with v0.1.11 and 7.0 to 7.2 ms with v0.1.12 (3.8 ms with v0.1.14
and the four settings of [TROUBLESHOOTING.md](TROUBLESHOOTING.md), "The frame rate is wrong").

### 4.4 shaders

The translated cache is SPIR-V keyed by shader hash, built from the game's own archives: `bf3.ard` and the four DLC
archives in add-on `010074F013263009`. The developer profile reads it from `xc3\build\boot\shader_cache\spirv`.
Index, extract and translate each archive into its **own** work folder:

```powershell
$h = 'third_party\fefw-recomp\tools\shaders\build\publish\win-x64\spirv_harness.exe'
$d = 'xc3\game\dlc\010074F013263009\romfs'
python tools\shader\cache\ard_index.py        --ard $d\bf3.ard --out work\shaders\bf3.tsv
python tools\shader\cache\extract_embedded.py --ard $d\bf3.ard --tsv work\shaders\bf3.tsv --out work\shaders\bf3
python tools\shader\cache\build_cache.py      --blocks work\shaders\bf3 `
       --cache xc3\build\boot\shader_cache\spirv --harness $h --jobs 10
# repeat for dlc01..04\bf3_dlc0N.ard, each with its own --out
```

Measured on 3.0.0: about 23,000 translated programs from the five archives. About 400 more blocks exist in no archive
(the game builds them at run time); the runtime writes them while it runs (`NXRT_NVN_DUMP_MISSING`,
`work\missing-xc3` in the developer profile), and `build_cache.py --blocks <that folder>` translates them. Formats and numbers:
[tools/shader/cache/README.md](../tools/shader/cache/README.md).

The cache is append-only: `build_cache.py` translates only what is missing.

## 5. Run

```powershell
.\tools\run\play.ps1 -Profile xc3dev                       # a window
.\tools\run\play.ps1 -Profile xc3dev -Headless -Seconds 60  # a scripted run
```

`config/profiles/xc3dev.ini` holds the paths (exe, dump, save, shader cache) and the environment; the environment the
retail build needs comes from `xc3_setup.py emit-env`, so a developer run and a player's run cannot drift apart. Logs
go to `work\logs-xc3\play-<time>.log`.

## 6. Releases

```powershell
pwsh -File tools\build\build-launcher.ps1      # launcher\src-tauri\target\release\Aionios.exe, builder paths stripped
.\tools\build\build-release.ps1                                        # with the Python and the harness
.\tools\build\make-package.ps1                                         # -> xc3\build\package\Aionios-Native-v<ver>-Windows-x64.zip
```

The package holds the launcher (`Aionios.exe`, `recomplauncher.json`), the engine (`engine\xc3_setup.py` and the
shader tools), the runtime (`runtime\xc3_rt.dll/.lib/.map`) and the bundled tools (Python, the shader harness,
`spirv-val`). Zig is not in it: the engine downloads the official archive once, with a pinned SHA-256
(`ZIG_VERSION`, `ZIG_SHA256` in `tools/setup/xc3_setup.py`), when `--prepare` is given `--fetch-zig`. No code, picture, sound or text of the game is in it (`engine\pipelines.seed` holds hashes and drawing state only, `docs/INVARIANTS.md` section 3): on the player's PC, `Aionios.exe --prepare` unpacks the `.nup`, lifts,
compiles with Zig, links against `xc3_rt.lib`, translates the shaders and writes `nxrt.ini`. The player's
side is described in `tools/build/PACKAGE-README.txt`, the engine in [tools/setup/README.md](../tools/setup/README.md).

## 7. Notes

* Never commit `xc3/game/**`, `xc3/build/**` or `work/**`: they hold game data and multi-GB build products
  (`.gitignore` covers them).
* The game is single-instance: close it before linking, and after it exits wait about 25 s before starting it again.
