# Quickstart

From a clean clone to the title movie. If a step fails, see [Common failures](#common-failures).

## If you downloaded the release

The release (`Aionios-Native-v<ver>-Windows-x64.zip`) needs nothing installed: no MSVC, no Python, no .NET. The Zig
compiler is downloaded by the first build (about 100 MB, from ziglang.org). You need your own copy of the game, version 3.0.0, as a `.nup` file with its add-on content.

- **With RecompLauncher:** add the game, pick your `.nup` when asked, and press Play. The launcher runs
  `Aionios.exe --prepare` for you, then `Aionios.exe --play`.
- **On your own:** unpack the folder somewhere with about 45 GB free, run `Aionios.exe`, choose your `.nup`, press
  **Build** and wait (it unpacks about 32 GB, lifts and compiles the game and translates about 23,000 shaders; a
  stopped build continues where it left off), then press **Play**.

A newer release unpacked over the same folder needs no extra step: the next start notices it and builds what
changed before the game opens, which takes longer that one time. It does not need the `.nup` again as long as the
unpacked files in `recompdata\cache\game` are still there.

Saves are in `recompdata\save`, logs in `recompdata\logs`. The package's `README.txt` has the details.

Everything below is the source path.

## Before you start

| you need | why |
|---|---|
| **your own copy of the 3.0.0 game** (the `.nup`, or its unpacked ExeFS and add-on content) | nothing is distributed with this repository |
| Windows 10/11 x64, a Vulkan 1.3 GPU, 16 GB of RAM | the runtime renders through Vulkan |
| about 45 GB of free disk for the unpacked game, plus the build | |
| the toolchain | VS Build Tools, LLVM/clang-cl, CMake + Ninja, Zig, .NET 10 SDK, Vulkan SDK, Python 3.12, vcpkg (`libvpx`, `libvorbis`), **PowerShell 7** |

Put the tools on `PATH`, or write a script that does and point `XC2_ENV` at it.

## 1. Clone, and get the recompiler

Clone this repository, then unpack the pinned recompiler archive into `third_party/nxrecomp` as described in
[BUILD.md, section 2](BUILD.md#2-sources-that-are-not-checked-in). Do not `git clone` nxrecomp: the commit this build
needs is no longer fetchable from upstream.

## 2. Put your dump in place

```
xc3\game\exefs\                  main, sdk, subsdk0..3, rtld, main.npdm
xc3\game\romfs\                  the program's own romfs
xc3\game\dlc\<add-on id>\romfs\  the add-on content (010074F013263009 holds bf3.ard, movie/, sound/)
```

`tools\setup\xc3_setup.py prepare` produces exactly this tree in `<data>\cache\game`; a junction from `xc3\game` to it
is fine.

## 3. Source dependencies (once)

```powershell
pwsh -File third_party\fefw-recomp\tools\textures\scripts\fetch_third_party.ps1
pwsh -File third_party\fefw-recomp\tools\shaders\scripts\setup_ryujinx.ps1
```

## 4. Lift, then link the release split

```powershell
.\tools\build\build.ps1 -LiftOnly
.\tools\build\build-release.ps1
```

`build-release.ps1` writes `xc3\build\release`: `dll\xc3_rt.dll` (the runtime) and its linker map, the Zig-linked
`xc3_boot.exe`, and the guest-name sidecar. `VCPKG_ROOT` must point at a vcpkg with `libvpx` and `libvorbis`: the build
refuses to produce a DLL without libvorbis.

## 5. Shaders, then play

Build the shader cache from `bf3.ard` and the DLC archives ([BUILD.md, section 4.4](BUILD.md#44-shaders)), then:

```powershell
.\tools\run\play.ps1 -Profile xc3dev
```

Logs land in `work\logs-xc3\`.

## Common failures

| symptom | cause |
|---|---|
| `missing module: ...\main` | the dump is not in `xc3\game\exefs\`, or you passed a relative `-Exefs` from another directory |
| `no working python` | Python is not on `PATH` and `XC2_PYTHON` is unset |
| `no zig.exe` | pass `-Zig`, set `XC2_ZIG`, or put Zig on `PATH` |
| `ForEach-Object : ... -Parallel` | you are on Windows PowerShell 5.1; use `pwsh` (PowerShell 7) |
| `libvorbis was not found` | `VCPKG_ROOT` is unset, or vcpkg lacks `libvorbis:x64-windows-static` |
| `no profile at ...` | `-Profile` names a file that is not in `config\profiles\` (the developer profile is `xc3dev`) |
| the window opens and closes | read the log: a missing dump or add-on path in the profile is the usual cause |

## Where to go next

- [docs/BUILD.md](BUILD.md) — the full build, the shader cache and the release package
- [docs/TROUBLESHOOTING.md](TROUBLESHOOTING.md) — it builds and runs but the screen is wrong, the driver crashes, or the frame rate is off
- [docs/ENVIRONMENT.md](ENVIRONMENT.md) — the toolchain in detail, and the pitfalls
