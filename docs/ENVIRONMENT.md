# Environment and toolchain

Everything needed to lift, compile and run the game on Windows from a checkout. Run
`pwsh -NoProfile -File tools\setup\check-env.ps1` first: it reports what is missing and can fill in the Python
packages the lifter needs. A player running a release needs none of this.

## 1. Host toolchain

Put these on `PATH`, or point `XC2_ENV` at a script that does it (the build scripts dot-source that script):

| tool | used for |
|---|---|
| CMake 3.28+ | the `xc3_rt.dll` build (`xc3/release`) |
| Ninja | the CMake generator |
| LLVM / `clang-cl` 18+ | compiling `xc3_rt.dll` (`llvm-objdump`, `llvm-mc`, `llvm-cxxfilt` come along) |
| MSVC 14.4x + Windows SDK 10.0.2xxxx | headers and libraries `clang-cl` links against |
| Zig | compiling the lift and linking `xc3_boot.exe` (`XC2_ZIG`, `PATH`, or the copy under `third_party/fefw-recomp/game-build/release/zig`) |
| Vulkan SDK 1.4+ | `spirv-val` and the other SPIR-V tools, validation layers |
| .NET SDK 10 | the shader harness (Ryujinx's translator) |
| Python 3.12 | the lifter, the setup engine and the shader tools |
| vcpkg | `libvpx` and `libvorbis` (`x64-windows-static`) for the runtime; set `VCPKG_ROOT` |
| Node.js + Rust/cargo | the launcher (`launcher/`, Tauri) |
| Git | the build stamp (`git describe`) |

```powershell
$env:XC2_ENV = '<path to your env script>.ps1'     # optional, if the tools are not on PATH
```

## 2. Python packages

| package | needed by |
|---|---|
| `lz4` | the lifter: NSO LZ4 segments (`nxrecomp/nso.py`) |
| `capstone` 5.0.9 exactly | the lifter: jump-table disassembly (`nxrecomp/jumptables.py`) |
| `zstandard` | `.nup` unpacking and the zstd records of the XC3 shader archives |
| `unicorn`, `pyelftools` | only upstream oracle and survey tools (optional) |

`tools\setup\check-env.ps1` installs `lz4`/`capstone`/`unicorn` for you if it can find them locally.
`ModuleNotFoundError: No module named 'lz4'` or `'capstone'` means the environment is incomplete.
`build-release.ps1` (without `-SkipPython`) builds an embeddable Python with `capstone`, `lz4`, `zstandard` and
nxrecomp inside; `build.ps1` prefers it when it exists.

## 3. Build and run

| what | command |
|---|---|
| lift | `tools\build\build.ps1 -LiftOnly` |
| link | `tools\build\build-release.ps1` (`xc3_rt.dll` with CMake + clang-cl, `xc3_boot.exe` with Zig) |
| play | `tools\run\play.ps1 -Profile xc3dev` |
| package | `tools\build\make-package.ps1` |

A checkout and a release run the same split; [BUILD.md](BUILD.md) has the details.

## 4. Data layout (read-only, never committed)

| path | what |
|---|---|
| `xc3\game\exefs\` | the 3.0.0 ExeFS: `main`, `sdk`, `subsdk0..3`, `rtld`, `main.npdm` |
| `xc3\game\romfs\` | the program's own romfs (only `dummy.bin`) |
| `xc3\game\dlc\<add-on id>\romfs\` | the add-on content; `010074F013263009` holds `bf3.ard`, `bf3.arh`, `movie\`, `sound\` |
| `xc3\build\boot\shader_cache\spirv\` | the translated shaders (`<hash>.spv`) |
| `work\save-xc3\`, `work\logs-xc3\`, `work\missing-xc3\` | the developer profile's saves, logs and run-time shader dumps |
| `work\` | scratch, git-ignored |

In a release the same things live under the player's data folder (`recompdata\`: `cache\game`, `cache\shaders`,
`save`, `logs`); see [tools/setup/README.md](../tools/setup/README.md).

## 5. Tools

| task | tool |
|---|---|
| environment check | `tools\setup\check-env.ps1`, `tools\setup\doctor.ps1` |
| address to symbol | `tools\analysis\symat.py` |
| `.nup` list / verify / unpack | `tools\analysis\nup_extract.py --list / --verify / --pkg N --out DIR` |
| guest function names for thread dumps | `tools\build\guest-symbols.ps1` (run by `build.ps1`) |
| patch one instruction (diagnostic) | `patch <addr> <orig> <new>` in `xc3\build\sites-<module>.txt`, then re-lift |
| log a function's arguments | `entryhook` + `NXRT_DEBUG_ENTRY` |
| dump memory at a crash | `[debug] dump_ptrs` / `dump_at` |
| GPU pass timings | `[prof] gpu_passes = 1` |
| collect a bug report | `tools\run\report.ps1` |

## 6. Diagnostics

Every switch lives in `nxrt.ini` next to the executable (or as an `NXRT_*` environment variable, which wins).

| switch | what it prints |
|---|---|
| `[gfx] validation = 1` | the Vulkan validation layer's complaints, with VUIDs. **Start here for anything that looks wrong on screen**: it is the only thing that says which call the driver rejected |
| `[gfx] log_fps = 1` | one line per second: mean/1% low/worst frame time, plus the GPU time of the present pass. A present pass of 0 ms with a black screen means the GPU is not doing the work |
| `[nvn] replay_stats = 60` | the replay phase breakdown every 60 frames (draw setup, call, out, per-phase µs) |
| `[prof] gpu_passes = 1` | GPU time per render pass and per non-pass operation (feedback copies, gaps, memory writes) |
| `[nvn] fb_debug = 1` | why a sampler binding is or is not treated as a self-sampled attachment |
| `[nvn] gpl = 0` | turns off `VK_EXT_graphics_pipeline_library`. **The first thing to try if the device is lost** (`vkQueueSubmit2` returning -4, a TDR in the event log) |
| `[nvn] async_submit = 0` | serialises submissions; narrows down a hang that only happens with several frames in flight |
| `[debug] dump_ptrs` / `dump_at` | dumps memory at a crash |

The log names the device's capabilities once, near the top:

```
gfx: features: geometry 1 float64 1 ... hostMemImport 1 pushDesc 1 uboRobustness 0
gfx: swapchain 2560x1440, 4 images, format 64, color space 1000104008 (hdr10), present mode fifo
```

If a line there says a feature is 0 that you expect to be 1, that is the first thing to look at.

## 7. Pitfalls

1. The sites tables (`xc3\sites\*.txt`, `xc3\build\sites-*.txt`) must stay **pure ASCII**: the lifter reads them as ANSI.
2. A lift is redone when its ExeFS module or its sites file is newer than the lifted code; delete
   `xc3\build\lift\<module>\.base` to force one.
3. `build.ps1 -LiftOnly` stops after the lift; the link is `build-release.ps1`.
4. Wait about 25 s after the game exits before starting it again; a fast relaunch hits
   `MapViewOfFileEx error 487` and the game asserts.
5. The game is single-instance: linking while it runs fails with `permission denied`.
6. Do not set `[gfx] present_mode = mailbox`: an HDR surface may not support it and it silently degrades.
