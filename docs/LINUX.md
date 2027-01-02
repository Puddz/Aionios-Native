# Linux port — implementation and plan

This page records the native Linux x86-64 build of Aionios Native and its portable AppImage (launcher, setup
engine, runtime, shader tools). The port builds from the same
sources as Windows, keeps the Windows path behind `#ifdef _WIN32`/`WIN32` guards, and ships no game data.
The status, verified results and remaining gaps are in [Implementation status](#implementation-status) below;
the rest of the page is the design and the phase plan that was followed.

Primary test machine: a Bazzite desktop. Then a Steam Machine and a Steam Deck (SteamOS, Gamescope, 16 GB).
The player's own `.nup` stays local; no game data enters the repository, the AppImage or any build output.

## Implementation status

**Implemented and verified on the Bazzite desktop (Fedora 45 host, AMD Radeon RX 9070 XT / RADV, Wayland/KDE):**

- The runtime is a Linux x86-64 build (`third_party/fefw-recomp/runtime/platform/linux/`): a hybrid Win32→POSIX
  shim (`win32_compat.cpp` and its `.inc` files, `win32_compat.h`, `win32_compat_inline.h`) over `mmap`/`mprotect`,
  `pthread`/futex, `memfd` sections, signals for vectored exception handlers, UTF-8 host paths and positioned
  `pread`/`pwrite` I/O. Linux backends exist for audio output (`audio_sink_linux.cpp`, SDL3), the album PNG writer
  (zlib), the host timezone rule (TZif reader), and the diagnostics stack walk (`process_vm_readv` + frame
  pointers). Windows-only vendor backends have explicit stubs in `gfx_stubs_linux.cpp` (see the feature table).
- `libxc3_rt.so` builds with clang + LLD through `xc3/release/CMakeLists.txt` and an explicit export version
  script (`xc3/release/src/xc3_rt_linux.map`); the runtime uses only the C boundary the stub/lifted code expects.
- `nxrt_tests` builds and runs on Linux; Linux-specific test hosts (SEH crash tests, Windows job objects, MSVC
  symbol maps, `NtQuery*` scheduler diagnostics) are guarded or skipped with a reason, and the remaining suites
  pass (see "Verification" below).
- AMD FSR upscaling and frame generation work natively from one FidelityFX SDK v2.4.0 tree
  (`runtime/third_party/amd_ffx_framegen_sdk`, `cmake/ffx_framegen.cmake`): FSR 3.1 upscaling and FSR 3 frame
  generation are built into `libxc3_rt.so` (one FidelityFX API/provider registry, generated shader blobs checked in),
  and the FSR 4 providers are built on the player's PC from AMD's SHA-256-checked FidelityFX SDK v2.4.0 DLLs with the
  pinned MIT `fsr4up-vk` and `fsr4fg-vk` sources (`third_party/fsr4up-vk`, `third_party/fsr4fg-vk`, using the Zig
  compiler `prepare` already fetched) into `<data>/bin/upscalers/fsr3/amd_fidelityfx_upscaler_vk.so` and
  `amd_fidelityfx_framegeneration_vk.so`. The launcher and F1 offer one AMD FSR choice (`fsr`, for upscaling and
  frame generation; legacy `fsr3`/`fsr4` are accepted as the same value): the runtime asks for FSR 4 and uses it
  whenever the connected provider offers it for the card, falling back automatically to the linked FSR 3.1
  upscaler / FSR 3 frame generation otherwise. Selecting FSR in the launcher or `play` prepares the FSR 4
  upscaler/frame-generation library together on demand. FSR 4 upscaling runs without auto exposure by default (its
  auto-exposure path can emit intermittent black frames); FSR 4 contexts and the first generated frame after
  generation resumes force a history reset. On the Bazzite RX 9070 XT / RADV machine both FSR 4 paths ran together
  at 60 game / 120 shown fps with the camera parsed from the G-buffer, removing both `.so` files fell back to
  FSR 3.1/FSR 3, and a scripted resize/swapchain recreation stayed at 120 shown fps with no Vulkan error. FSR frame
  generation can be switched Off on and on/off live in the F1 menu (or the developer hot file) without a restart;
  the FidelityFX swapchain is installed at start-up while frame generation is off.
- `tools/setup/xc3_setup.py` is platform-aware: Linux binary names (`libxc3_rt.so`, `xc3_boot`, `zig`,
  `bin/python3`), the pinned Zig `x86_64-linux` archive, Linux compile/link flags, bundled harness and
  `spirv-val`, and a writable default data folder for the read-only AppImage.
- The pinned shader harness is published for `linux-x64` (self-contained .NET) and translates the game's shader
  archives with `spirv-val` from Debian's static SPIRV-Tools build; the cache stays append-only.
- The lifter package bundled in the AppImage is patched with the full `tools/lifter/patches` set by
  `build-linux.py` (`tools/lifter/apply_patches.py`, pure Python). The build metadata's recipe key includes the
  lifter's own source signature, so replacing the bundled lifter re-translates and recompiles an existing install
  on its next start.
- `tools/build/build-linux.py` assembles the release `AppDir`/`.AppImage`: `usr/bin/Aionios` (Linux Tauri
  launcher), root `AppRun` and root `Aionios` CLI wrapper, `recomplauncher.json`, `libxc3_rt.so` + `xc3_rt.map`,
  the engine and tools, bundled Python 3.12 + nxrecomp, the shader harness and `spirv-val`, licences, desktop file
  and icon; it runs `check_package_private.py` before packing. `tools/build/linux/AppRun` starts the launcher
  (window/command mode) when present, otherwise the engine CLI directly; RecompLauncher reads the embedded manifest,
  unpacks the AppImage to a plain folder, and starts `AppRun`/root `Aionios` with `--prepare` and `--play`.
  `xc3_setup.py` writes `{data}/prepare.done` only after a build succeeds (and removes it before starting one), which
  is the RecompLauncher completion marker.
- The GitHub Actions workflows: `.github/workflows/release.yml` builds the Windows ZIP and the Linux AppImage on a
  version tag (or manual dispatch) and uploads both as downloadable workflow artifacts only; publishing releases
  stays with the maintainer's existing tested-and-scanned release process. Its Linux
  job installs clang-18 on `ubuntu-22.04`, fetches and patches the pinned nxrecomp, runs the Python/CI checks and
  `nxrt_tests --all` **before** building the harness, launcher and AppImage, then unpacks the finished AppImage
  and smoke-tests its manifest, `AppRun`, root `Aionios` and engine `status`/CLI entry points (without game data)
  before upload. `.github/workflows/cpp-build.yml` also has a `linux-cpp-build` job (same Ubuntu 22.04/clang-18
  baseline) that compiles `nxrt_tests` and `libxc3_rt.so` on C++/CMake changes on pushes and pull requests; the
  repository-check workflow runs the Python gates on every push and pull request.
- On the Bazzite desktop the engine's full `prepare` took the player's own `.nup` (extract, lift all seven modules
  on Linux, compile with Zig `0.17.1`, link the ELF `xc3_boot`, translate the archives' shaders, prepare the
  pipelines) and `play --headless` ran the game at 60 fps during load with Vulkan replay (RADV), SDL3 audio at
  48 kHz and screenshots written by the replay harness. With input scripting the title screen and menus render
  (the title art, logo, "Press Any Button", Extra Content page and title menu were captured). The graphical
  Tauri launcher was opened and the windowed game booted to the first screen on the same Bazzite desktop.
- Gamepads: the first Ubuntu 22.04 build configured SDL3 without `libudev-dev`/`libusb-1.0-0-dev`, so SDL3 had no
  HIDAPI backend and a Steam Controller was not enumerated. The host packages, CI list and the release configure
  check now require them (the configure fails if SDL3 finds neither backend). Rebuilt `libxc3_rt.so` logs
  `platform: gamepad 6 added: "Steam Controller" ... rumble=1 gyro=1` for the Valve Steam Controller Puck
  (`28de:1304`), opens the pad and enables its sensors; an SDL3 open/poll test confirms the pad opens with its
  buttons and axes.
- Steam Input (`runtime/src/gfx/platform.cpp`, `runtime/src/gfx/steam_input.h`, tested by
  `runtime/tests/test_steam_input.cpp`): a process launched by Steam sets `SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD`
  before SDL initialises, accepts Steam's virtual gamepad (`28DE:11FF`) and, while it is open, ignores physical
  gamepads so Steam Input's mappings and Steam Deck/Game Mode controls are authoritative; if no virtual pad exists
  (Steam Input off), physical controllers via SDL HIDAPI remain in use. Outside Steam the native HIDAPI path keeps
  gyro and rumble. `SDL_GAMEPAD_TYPE_STEAM` uses Xbox-style prompts. On desktop KDE Wayland a native-Wayland window
  is invisible to Steam's X11 focus tracking, so Steam can stay on its Desktop Configuration and inject
  keyboard/mouse; launching the shortcut through Steam with `SDL_VIDEODRIVER=x11` (the local desktop shortcut
  wrapper does this) lets Steam focus the game window and load its gamepad template. Game Mode / Gamescope uses
  Steam's normal focus handling. Steam Deck and Steam Machine interactive validation is still pending.
- Graphics presets: a fresh install on a detected Steam Deck (SMBIOS `Jupiter`/`Galileo` or `SteamDeck=1`) or
  Steam Machine (SMBIOS product containing `Fremont`) is seeded with that device's preset (Deck: 1280x720, 16:10,
  handheld mode, 30 fps, mailbox, Auto low latency; Steam Machine: no resolution/aspect/HUD change, 60 fps, mailbox,
  Auto low latency, 67% render quality, default draw distances/shadows and AMD FSR with automatic version selection). Only the Steam Deck
  preset on a handheld host selects handheld mode; every
  other preset and desktop host stays docked, while a manual Custom handheld choice is preserved. The runtime reads
  `/sys/class/dmi/id` directly on native Linux; the launcher and RecompLauncher expose the same presets. Values are
  starting points until the Deck and Steam Machine hardware validation below is done.
- AMD/RADV pool imports on Linux use **native dma-buf BOs** instead of `VK_EXT_external_memory_host` userptr BOs
  (`nvn_gpu_pool.cpp`, `platform/linux/win32_compat*.cpp`, `nxrt/memory.h`). amdgpu's submission path re-pins
  every page of every userptr BO in the command buffer's BO list on every submit; the game's multi-GiB pools cost
  ~16 ms per frame in `DRM_IOCTL_AMDGPU_CS` (and unmapping a pool page under a live submission failed with
  `-EFAULT` -> `VK_ERROR_DEVICE_LOST`). A host-visible cached-coherent GTT `VkDeviceMemory` is now exported as a
  dma-buf and mapped over the guest VAMM pages; `VirtualFree(MEM_DECOMMIT)`/`VirtualAlloc(MEM_COMMIT)` keep the
  same BO pages. The opening cutscene then runs at a locked 60.0 fps (was 24 fps; render submit 0.2-0.6 ms). The
  native path asks `vkGetPhysicalDeviceExternalBufferProperties` for the exact pool buffer usage and dma-buf handle
  type (checking export support and `DEDICATED_ONLY_BIT`, and chaining `VkMemoryDedicatedAllocateInfo` when required)
  rather than keying on the vendor ID; any unsupported driver, GPU or Mesa version falls back to the host-pointer
  import. Mapping replacement protects writable guest pages and parks write faults in the signal handler until the
  new mapping and its permissions are complete, so concurrent CPU writes or background pool prefetches cannot lose a
  store; mprotect/remap failures restore the old mapping before the dma-buf BO is freed, and chunk destruction keeps
  a BO alive rather than freeing it under a still-live guest mapping. `test_svc_memory.map_physical_memory_dmabuf_backed`,
  `dmabuf_bind_unbind_does_not_lose_concurrent_writes` and `dmabuf_bind_rejects_invalid_inputs_and_keeps_old_mapping`
  cover bind/decommit/remap/unbind, the concurrent-write transition and failure paths. Bind failures that cannot
  restore the old mapping are returned as an explicit failed-mapped outcome (the BO is kept alive and host-pointer
  fallback is skipped). Replacement/restored mappings are moved one final-protection VMA at a time via `mremap`, so
  mixed page protections do not require Linux 6.17's multi-VMA `mremap` and work on Linux 6.12 LTS; on failure only
  the still-unmoved source suffix is unmapped, never the holes freed by already-moved runs. Background texture
  preparation and storage hashing now use the Linux fault guard (`nxrt_fault_catch`) like the Windows SEH path, so a
  texture page the game unmaps or decommits while a background job reads it skips that job instead of crashing.
- On **integrated Radeon with RADV**, Faster GPU memory can keep a separate copy of the buffers used by a
  frame. That lets the CPU prepare the next frame while the GPU is still working on this one. Automatic capture
  requires dma-buf write tracking and at least 8 GiB free in the Vulkan device-local budget at startup. Copies
  grow on demand up to a quarter of the heap or 3 GiB, whichever is smaller. They use shared system RAM.
  Turn off Faster GPU memory and restart to save that space. An explicit `[nvn] pool_mirror_mb` still takes
  precedence over the automatic budget.
- VAMM pool mirrors on Linux use **page-protection write tracking on dma-buf-backed pages**. The guest CPU mapping is
  now separate from the GPU's BO, so making written pages read-only with `mprotect` is safe and the GPU is unaffected;
  `write_watch.cpp` tracks CPU writes through the existing SIGSEGV handler, keeps a sparse written-word bitmap, and
  `capture_poll` re-arms written pages read-only during the `mirror_capture` submit capture. This turns on
  `mirror_capture` and the device-local pool copies on Linux (`[memory] vamm_write_watch` defaults true on both
  platforms; the old soft-dirty shadow tracker remains opt-in only for non-dma-buf alias pages). The snapshot-isolated
  copy is the fix for the character/menu flicker and shimmering that appeared above 60 fps: the GPU reads the bytes
  from each submission's submit call while the game writes the next frame. In a scripted headless field run, 120 fps
  cap held 119.8-120.0 fps with 18 pool mirrors (1389 MiB), ~0.9-1.0 GiB CPU writes captured per 10 s, zero `untracked`
  live reads and no `VK_ERROR`/device-lost; at the 240 fps cap the field ran ~174 fps (baseline without mirrors ~213
  fps), with the same zero `untracked` escapes and no errors. Visual confirmation on a 120/240 Hz display is still the
  player-side test.
- `nxrt_tests` on Linux covers the new tracker: `svc_memory.vamm_dmabuf_write_protection_tracks_writes` checks
  dma-buf detection, write faults (including a same-value write), `capture_poll` re-arm/report and validity.
- Wayland FIFO throttling (`runtime/src/gfx/vk_renderer.cpp`, `fifo_throttle.h`,
  `runtime/src/gfx/extras/framegen_ffx.cpp`): on the Bazzite KDE desktop a Wayland FIFO swapchain could be paced at
  ~20 fps (observed with `vkcube`, the game's plain FIFO window, and FSR frame generation, whose replacement
  swapchain forced FIFO over the renderer's immediate/mailbox choice). The renderer now watches FIFO acquire/present
  waits on Linux and, after two consecutive ≥1 s windows that are each mostly individually slow frames (≥65 % of
  frames at ≥40 ms per frame with ≥30 ms and ≥65 % in acquire/present), rebuilds the swapchain with mailbox (or
  immediate) for that session, logging the fallback and leaving `[gfx] present_mode` unchanged. One prolonged
  compositor stall in an otherwise healthy 60 fps session therefore does not trigger the fallback. The FidelityFX
  replacement swapchain no longer forces FIFO on Linux, so `frame_gen` keeps the renderer's immediate/mailbox mode;
  `fifo_throttle` unit tests cover the detector's trigger, healthy/slow-but-not-blocked cases, a single 1.1 s stall
  at different positions in the sampling window, and the required consecutive-window streak. Under gamescope FIFO
  still works as before.
- Linux `VirtualQuery`/`/proc/self/maps` cache fix (2026-12-28): `MapPhysicalMemory` validates each 64 KiB granule
  through `VirtualQuery`, and every `VirtualProtect` write-tracking change, `VirtualAlloc` reservation and `VirtualFree`
  release bumped the maps generation, forcing every following `VirtualQuery` to re-read and parse `/proc/self/maps`
  (20-26 ms per check, bursts of them in field/menu content loads, producing 0.5-5 s freezes and fps swings).
  Registered protection changes and new reservations now leave the maps cache alone, `VirtualQuery` answers registered
  ranges from `g_mem` and stops free gaps at the next registered region, released registered ranges are removed from
  the cached snapshot in place, and the maps file is parsed from one buffered read. `memory.virtual_query_tracks_registered_mappings_without_map_reload`
  covers it. A follow-up race fix captures the maps generation before reading `/proc/self/maps`, so a concurrent
  direct mapping (for example an IPC staging buffer) created while another thread reloads the cache is not hidden
  from `is_mapped()` until the 500 ms refresh; `memory.aligned_allocation_stays_visible_while_maps_cache_reloads`
  covers the concurrent case. A scripted 240 fps field/menu run with the player's save (title → field → movement →
  attack → menu) now shows no watchdog freeze after boot (was 0.5-1.2 s freezes on movement and on opening the main
  menu), steady 192-207 fps in field (was 151-194 with repeated stalls) and no slow frame over 300 ms after entering
  the field.
  Two game-driven loading pauses remain: the boot-time title asset load (~1.9 s on this machine, down from ~3.4 s
  once the maps reload storm was removed) while the game's own CPU loading code runs, and one ~0.55 s texture upload
  and memory-pool import pause when the field first loads.
- The runtime and launcher are built in the Ubuntu 22.04 / glibc 2.35 environment; `libxc3_rt.so` requires at most
  GLIBC_2.35 and only libc, libm and libz at run time (libvpx, libvorbis, ogg, SDL3, dav1d, libstdc++ and libgcc are
  linked in; SDL3 dlopens the host's `libudev.so.1`, and `libusb-1.0.so.0` for controllers that need libusb, at
  run time for HIDAPI gamepads).
- Scripted New Game route on the Bazzite desktop: `XC2_PRESS` presses A through the title and New Game menus, the
  opening film plays at 60.0 fps with no device loss, and holding X when the on-screen "X Skip Event" prompt
  appears skips the event chain to the playable field. A then advances the Auto-Attack tutorial and reaches the
  first battle against three Lv 1 Agnus Attackers. Captured frames show the party HUD (Noah, Eunie, Lanz, Mwamba
  with HP and levels), the enemy HP bar and target marker, the objective list, auto-attack/arts indicators,
  characters and enemies, damage numbers and arts effects. The log reports 60.0 fps through the fight (59.9 fps
  over the 10 s battle window) and 0 `VK_ERROR`/device-lost lines. The captures stay in the git-ignored `work/shots`
  tree; no game-derived image is tracked. The route was repeated after merging upstream v0.1.144 (`AppImage` prepared
  with the patched lifter and new runtime, then `play --headless` with the same scripted presses): the battle frames
  still show the party, enemies, HUD and effects, the fight window holds 59.9-60.0 fps, and the log has no
  `VK_ERROR`/device-lost lines. The earlier desktop rough edge (controller accompanied by pointer/keyboard-style
  input; right stick moving the desktop pointer as well as the camera) was Steam's Desktop Configuration staying
  active because Steam could not see the native-Wayland game window; see the Steam Input bullet above.

**Not yet verified here / known gaps:**

- Steam Machine and Steam Deck (Gamescope/HDR, Deck controls, suspend/resume) have not been run yet; the AppImage
  is built against the pinned old-glibc toolchain so those hosts can run it, but they still need validation.
  The graphics preset values (and the fresh-install device detection) are likewise untested on those machines.
- AMD FSR frame generation (`[dlss] frame_gen = fsr`, auto FSR 4/FSR 3) was verified on the Bazzite desktop
  (RADV, Radeon RX 9070 XT) under `gamescope --backend headless` at 1280x720/144 Hz with the scripted route: FSR 4
  builds its native provider on first use from AMD's DLL, parses the XC3 G-buffer camera, and reports 60.0 game fps
  and 120.0 shown fps (120 of 120 frames generated). Toggling the hot file from `frame_gen = 0` to `fsr` and back
  while in the field applied live without a restart (120 shown fps on, 60 off, then 120 again with no errors); dumped
  real/generated frame triples show interpolated content while the camera moves. The 60 Hz headless cap shows 60 fps
  because the FFX swapchain presents into the 60 Hz display; vsync off/144 Hz is needed to see the generated frames.
  DLSS Frame Generation is implemented for Linux NVIDIA through sl-ngx's presenter (see below), but has not yet been
  run on an RTX card here.
- FSR 4 upscaling with auto exposure disabled was checked headless at 2560x1440 native for ~3500 frames: the log
  shows `FSR 4.1.2 (fsr4up-vk) ... auto exposure 0`, no isolated full-frame black frames (only the game's own
  loading fades), and no Vulkan/device errors. A same-frame A/B on the field scene showed mean brightness 45.0 with
  auto exposure vs 45.2 without (essentially identical).
- The launcher and early windowed boot were exercised interactively (to the first screen); full windowed play,
  the F1 overlay/HUD editor, F8 bug report and mods are wired through the same code paths as Windows and
  unit-tested, but were not exercised interactively in the automated runs.
- DLSS/DLAA on Linux NVIDIA is implemented through NVIDIA NGX with the MIT `sl-ngx` provider
  (`runtime/src/gfx/extras/temporal_dlss_ngx.cpp`). `xc3_setup.py dlss` (or choosing DLSS in the launcher) downloads
  NVIDIA's DLSS SDK v310.9.16 Linux headers/core and DLSS/DLSS-G model libraries on the player's PC (NVIDIA RTX SDKs
  License; never committed), builds `libsl_ngx.so` with Zig into `<data>/bin/upscalers/ngx/`, and the runtime loads
  it with `dlopen`. The F1 and launcher hide DLSS on non-NVIDIA devices. DLSS Frame Generation uses the same provider
  and sl-ngx's presenter on a second graphics queue: the renderer draws into offscreen targets, evaluates
  `kFeatureDLSS_G` after the UI, and hands the generated and rendered frames to the presenter (SDR output; HDR falls
  back to ordinary presentation). The provider build/loader and setup path were exercised on the AMD test host;
  a player confirmed DLSS upscaling on an RTX 5070 Ti (#89); **DLSS-G on a real NVIDIA card is still unconfirmed**. RenHDrum HD Rumble and Media Foundation movie HLE remain unavailable on Linux. AMD FSR (one choice:
  FSR 4 automatically where offered, FSR 3.1 elsewhere) for temporal upscaling and frame generation, FSR1/NIS/TAAU,
  Vulkan replay, SDL3 audio, input, HDR swapchain and the Wayland path stay.
- The Tauri launcher requires the host's `webkit2gtk-4.1` and GTK 3 runtime libraries (not bundled into the
  AppImage; they are present on Bazzite/SteamOS desktop sessions). The CLI `AppRun` path needs only the game's
  Vulkan driver and desktop session.
- **VAMM page-protection tracking requires dma-buf-backed pages.** On Linux it is enabled automatically for alias
  pages covered by the native dma-buf BO import (AMD/RADV). Drivers that fall back to the host-pointer/userptr import
  cannot use `mprotect` (amdgpu's userptr pin fails with EFAULT on a read-only page), so they keep reading alias
  pools in place unless `[memory] vamm_write_watch = 1` selects the slower shadow-snapshot + soft-dirty tracker in
  `platform/linux/win32_compat_core.inc` (correct, exercised by `nxrt_tests`, but can hitch during its periodic
  soft-dirty clear). At a 240 fps cap the extra per-frame write tracking and mirror capture cost ~18% compared with
  the no-mirror baseline (~174 vs ~213 fps in the scripted field run); 120 fps and 60 fps holds its cap.
- Linux host-frame symbolisation from ELF linker maps is not implemented yet; crash/thread dumps still carry
  addresses, module+offset and guest names (`guest-symbols.names` / `xc3_rt.map` available for lookup).
- Hardware video decode (VA-API/Vulkan Video) and hardware telemetry are not implemented; CPU decoders (dav1d,
  libvpx, libvorbis) remain the fallback when built with those libraries.

## 1. Goals and non-goals

**Goals**

- Native Linux x86-64 build from the same sources as Windows.
- One portable AppImage with everything included: the Tauri launcher, `xc3_setup.py`, the runtime, the bundled
  Python side, the shader harness, `spirv-val`, the tools and the licences. Nothing is installed system-wide and
  no root is needed; the host only provides the GPU driver (Vulkan 1.3), the desktop session and FUSE.
- Works on immutable distributions (Bazzite, SteamOS) without layering packages.
- Full feature set: every launcher option, F1 setting and gameplay feature stays, with a Linux backend where
  the Windows API has no Linux equivalent (table in section 4).
- The player still builds the game half on their own PC from their own dump. The AppImage ships no game code,
  no shader cache and no keys.
- Data formats stay portable: `recompdata/` (settings, saves, shader cache, logs, mods) is laid out and named
  the same, so a save or config moves between Windows and Linux.
- The existing invariants hold: append-only shader cache, single-instance operator-owned game, ASCII hook
  tables, `MODIFICATIONS.md` for every edit under `third_party/fefw-recomp/`.

**Non-goals**

- No emulator, no decryption, no game files.
- Not replacing the Windows release path.
- Flatpak/Snap, Steam store packaging or a Steam Deck installer are out of scope; the AppImage is the artifact
  and can be added to Steam as a non-Steam game.

## 2. What the tree needs before it can run on Linux

| Area | Windows coupling | Work |
|---|---|---|
| `third_party/fefw-recomp/runtime/CMakeLists.txt` | `if(NOT WIN32) FATAL_ERROR`; MSVC runtime `/MT`, clang-cl switches, PE link flags (`/MAP`, `/STACK`, `/HIGHENTROPYVA`) | Platform branch: clang/LLD on Linux, portable link flags, shared library with hidden visibility |
| `runtime/src/mem/memory.cpp` | `VirtualAlloc`/`VirtualProtect`/`VirtualFree`, fixed guest ranges, guard pages, lazy commit on fault | `mmap(MAP_FIXED_NOREPLACE)`/`mprotect`/`munmap`; fault-driven commit via `SIGSEGV`; same address layout |
| `runtime/src/kernel/`, `src/os/sync.cpp`, `src/core/fiber_hle.cpp` | Win32 threads, TLS, events, SRWLOCK/critical sections, waitable objects, fibers | pthreads, futex-backed waits with timeouts, `ucontext` or small asm for fibers; keep priorities and the watchdog |
| `runtime/src/services/`, `src/diag/` | 13 + 10 `windows.h` users; `dbghelp`/`psapi`/`toolhelp` stack walks; pipes, handles | POSIX leaf services; backtrace/`libunwind` stack walks; signal-based crash reporter |
| `runtime/src/media/` and `src/services/audren` | XAudio2, WASAPI (`mmdeviceapi.h`), `mmsystem.h`, D3D11VA FFmpeg | SDL3 audio or PipeWire/PulseAudio output backend; FFmpeg VA-API/Vulkan Video for hardware decode; keep CPU decoders |
| `runtime/src/gfx/extras/` | `win_display.cpp` (Win32 display/HDR), `framegen_ffx.cpp`, `temporal_dlss.cpp`, Streamline import library | Linux display implementation in `platform.cpp`; `temporal_dlss_ngx.cpp` over `sl-ngx`/NGX for DLSS/DLAA; `framegen_linux.cpp` adds DLSS-G through the sl-ngx presenter |
| `runtime/src/gfx/hw_telemetry.cpp`, `hd_rumble.cpp` | DXGI/PDH queries, `renhdrum.dll` | sysfs/DRM/NVML telemetry; SDL3/hidraw rumble |
| `runtime/src/gfx/platform.cpp` | SDL3 plus Win32 window handle plumbing | SDL3 Wayland/X11 surface and window properties |
| `xc3/release/CMakeLists.txt`, `xc3/src/xc3_stub.cpp`, `rt_stub.cpp`, `stub_main.cpp` | MSVC flags, `xc3_rt.dll` + `.lib`, `__declspec(dllexport/dllimport)`, `x2_audio301.cpp` / `x2_opus301.cpp` / `combat/` Win32 bits | Build `libxc3_rt.so` with default-visibility exports where needed; Zig links an ELF `xc3_boot`; replace the four Win32 uses |
| `third_party/fefw-recomp/recomp/include/nxrecomp/cxx.h` | `NX_FROM_RUNTIME` is `__declspec(dllimport)` under `_WIN32`; `_MSC_VER` intrinsics | ELF visibility path, GCC/Clang intrinsics |
| `third_party/nxrecomp` (pinned tarball) | Not checked in; Python CLI | Verify lift runs on Linux; patch include/platform assumptions if any, recorded in the pinned tool's notes |
| `tools/setup/xc3_setup.py` | Hardcoded `python.exe`, `zig.exe`, `spirv_harness.exe`, `spirv-val.exe`, `xc3_boot.exe`, `xc3_rt.dll`; `CREATE_NO_WINDOW`; DLSS command | Platform table for binary names, bundled tool paths, Zig `linux-x64` archive + SHA-256, Linux harness/`spirv-val`; data folder default outside the read-only AppImage |
| `tools/build/*.ps1` | PowerShell 7, Windows paths, `clang-cl`, `.lib`/`.exe` packaging | Python build driver (shared with Windows) or shell equivalents; Linux release and AppImage scripts |
| `launcher/src-tauri/src/*.rs` | `winreg` GPU probe, `taskkill`, `cfg(windows)` process handling, `.exe` paths | `cfg(unix)` branches: signals instead of `taskkill`, sysfs/lspci GPU probe, no console flags |
| Packaging | Windows ZIP only | AppDir layout, `AppRun`, `.desktop`, icons, `appimagetool`; container recipe in `tools/build/` |
| CI | `cpp-build.yml` builds on Windows | Windows + Ubuntu 22.04 jobs: `libxc3_rt.so`, `nxrt_tests` (Linux C++ job on pushes/PRs), release job runs checks/tests before AppImage packaging and smoke-tests the unpacked image |

Portable already: the Vulkan replay layer, volk/VMA/ImGui, SDL3, SPIR-V translation and the shader cache tools,
the `eh` unwinder core (`setjmp`/`longjmp`), all Python mod/model/shader tooling, and Tauri itself.

## 3. Target architecture

```
Aionios-Native-v<ver>-Linux-x86_64.AppImage
  AppRun  ->  usr/bin/Aionios (Tauri launcher, WebKitGTK)  or  direct CLI
  Aionios ->  CLI wrapper for RecompLauncher (unpacked folder / local build)
  recomplauncher.json  (embedded Easy Setup manifest; Windows + Linux programs)
                    |
                    v
              usr/share/aionios/engine/xc3_setup.py  (bundled Python 3.12)
                    |  reads the player's .nup (local, never shipped)
                    v
              <data>/cache/game/{exefs,romfs,dlc/<id>/romfs}
                    |  nxrecomp (bundled in Python) + Zig linux-x64 (downloaded once, SHA-256 pinned)
                    v
              <data>/bin/xc3_boot  (ELF: stub + player's lifted code)
                    |  links
              usr/share/aionios/runtime/libxc3_rt.so + xc3_rt.map   (runtime + boot code, shipped in the AppImage)
                    |  Vulkan 1.3 (host GPU driver) + SDL3
                    v
              SPIR-V shader cache (append-only)  <- spirv_harness (linux-x64, self-contained .NET) + spirv-val
```

- The split, build stamp check and failure modes stay as on Windows; the names lose `.exe`/`.dll` and the link
  target becomes `libxc3_rt.so`.
- The lifted code and the runtime meet at the existing C boundary (`NxModule`/hook tables/AArch64 state). Keep
  any C++ standard-library types off that boundary; pick one standard library for both halves (clang with
  libc++ or strictly C ABI) and pin the choice in the build scripts.
- `recompdata/` keeps its layout (`bin/`, `runtime/`, `cache/`, `save/`, `logs/`, `mods/`, `nxrt.ini`,
  `controls.ini`). Since the AppImage mount is read-only, the engine's default data folder moves to a writable
  location (`$XDG_DATA_HOME/aionios` or the folder the launcher picks); `RECOMPLAUNCHER_DATA` still overrides.
  Relative paths inside the INI files stay platform-neutral.
- The shader harness and `spirv-val` ship as Linux binaries inside the AppImage. Zig is not shipped: the setup
  engine downloads the pinned `linux-x64` archive once, with its own SHA-256, exactly like `zig.exe` today.

## 4. Feature parity matrix

Nothing is dropped. Where a vendor runtime does not exist on Linux, the option stays visible and reports
unavailable on that platform, the same way it already does on unsupported hardware on Windows.

| Feature | Windows implementation | Linux plan |
|---|---|---|
| Launcher: setup, play, settings, folders, mods, saves, bug report | Tauri 2 / WebView2, `winreg` GPU probe, `taskkill` | Tauri 2 / WebKitGTK 4.1, `cfg(unix)` GPU probe (sysfs/lspci), signals; verify WebKit bundling vs host package |
| Setup engine, `recomplauncher.json` CLI | `xc3_setup.py` | Same engine, platform table (binary names, data folder, tools); manifest ships inside the AppImage with Windows/Linux program entries (`Aionios.exe`, AppImage, root `Aionios`), Linux glibc 2.35/Vulkan 1.3 requirement, Zig download option on Linux, and `prepare.done` marker |
| Lift, compile, link | nxrecomp + Zig → `xc3_boot.exe` + `xc3_rt.dll` | nxrecomp + Zig → `xc3_boot` + `libxc3_rt.so` |
| Mods (romfs overlay, `.ips`/`.pchtxt`, cheats, model conversion) | Python tools, built-in patches at setup | Same tools; check case-sensitive path lookups in overlays and archive indexes |
| Shader cache and `prepare-shaders` | Harness `win-x64`, `spirv-val.exe`, append-only cache | Harness `linux-x64`, Linux `spirv-val`; same cache format and append-only rule |
| Vulkan replay, resolution, window modes, frame limit, FSR1/NIS/TAAU, cutscene playback | volk/VMA/SDL3 | Same code; SDL3 Wayland/X11 surface; verify on RADV (Steam Deck/Machine, Bazzite) |
| DLSS / DLAA | NVIDIA SDK DLLs downloaded on request (Windows); Linux downloads NVIDIA's DLSS SDK Linux NGX files and builds the MIT `sl-ngx` provider on the player's PC | NVIDIA RTX only; hidden on other GPUs. Windows uses Streamline; Linux uses `temporal_dlss_ngx.cpp` over NGX |
| Frame generation | AMD FFX API / DLSS FG | One AMD FSR choice: FSR 3 built into the runtime from the MIT FidelityFX SDK v2.4.0 sources (same library/API as FSR 3.1 upscaling) and FSR 4 through fsr4fg-vk, built on first use from AMD's downloaded DLL and Zig (Radeon RX 9000), falling back to FSR 3 automatically elsewhere. FSR frame generation toggles live in F1. NVIDIA DLSS Frame Generation (RTX 40+) uses the sl-ngx presenter on Linux; HDR output falls back to ordinary presentation, and validation on an RTX card is still pending |
| HDR | Win32 display metadata + Vulkan HDR swapchain | Vulkan HDR swapchain along the SDL3 Wayland/`Gamescope` path (KDE Plasma HDR on Bazzite, Gamescope on Steam Deck OLED); SDR fallback on X11 |
| Audio (game, film, voice) | XAudio2 / WASAPI, audren HLE, libvorbis/dav1d/libvpx | SDL3 audio or PipeWire/PulseAudio output backend; keep HLE core and CPU decoders |
| Hardware video decode | FFmpeg D3D11VA (optional download) | FFmpeg VA-API / Vulkan Video; CPU decoders remain the fallback |
| Input: controller, keyboard/mouse, Steam Deck controls | SDL3 gamepad/keyboard | SDL3 on Wayland/X11; Steam Input virtual gamepad under Steam/Deck/Game Mode, native HIDAPI outside Steam; verify Steam Deck built-in pad, gyro/touch if exposed |
| HD rumble | `renhdrum.dll`, `hidsdi` | SDL3 rumble / `/dev/hidraw` backend; degrade gracefully when a pad has none |
| HW telemetry overlay | DXGI/PDH/NVML queries | sysfs/DRM (`amdgpu`) and `libnvidia-ml.so`; same F1 display |
| F1 menu, HUD editor, F8 bug report | ImGui overlay, PNG capture, log bundle | Same UI; screenshot via SDL3/portal; bundle uses Linux paths |
| Crash diagnostics | SEH/dbghelp stack walk with `xc3_rt.map` | Signal handler (`SIGSEGV`/`SIGBUS`/`SIGILL`) + backtrace/`libunwind` + map file |
| PGO / LTO | Windows `xc3_rt.profdata`, ThinLTO | ThinLTO with LLD and a profile of its own, `xc3_rt.linux.profdata` (Clang 23 or newer; the release build with Clang 18 uses neither) |

## 5. Platform layer design

- Add an internal OS layer inside `third_party/fefw-recomp/runtime` (headers used by the runtime, compiled per
  platform): virtual memory, sync primitives, threads/TLS, clocks/timers, file access, dynamic loading. Code
  outside that layer keeps calling the same operations. Windows implementations stay under `#ifdef _WIN32`.
- Memory keeps the same guest address layout: fixed reservations at the same high addresses, guard regions,
  `mprotect`-based protection changes, and a `SIGSEGV` handler that decodes the faulting address to perform the
  lazy commit. A thread cannot be pre-empted by the kernel the way a Win32 fault is, so the handler path is
  tested against the existing memory tests first.
- Threads and waits map to pthreads/futex; timeouts, priorities and the starvation/watchdog logic have to keep
  their order. `fiber_hle` is the riskiest piece and gets its own test group before any game code runs.
- Files are UTF-8 `openat`/`stat`; the Windows UTF-16 path helpers map to UTF-8. Overlay/mod lookups must not
  depend on case-insensitive matching. Paths inside INI files stay `/`-separated and relative.
- Diagnostics: crash and `F8` report paths produce the same bundle contents; symbolisation uses the shipped
  `xc3_rt.map`.
- Display/audio/telemetry are separate backend files selected at compile time (`_WIN32` vs. Linux), not shims.

## 6. Toolchain and build

- Build in a container based on an older glibc (Ubuntu 22.04, glibc 2.35) so the AppImage runs on Bazzite and
  SteamOS without version pinning. On Bazzite the container runs through `podman` (or `distrobox`); the immutable
  host is untouched. The build script and CI workflow document the exact packages.
- Compiler: clang + LLD (same family as clang-cl, and the compiler Zig uses for the lifted code). Dependencies:
  SDL3, volk, Vulkan-Headers, VMA, ImGui, zstd, dav1d via the existing FetchContent; libvpx, libvorbis, ogg
  from the container (static dev packages) or built from source.
- Runtime build: `libxc3_rt.so` plus `xc3_rt.map`; hidden visibility with an explicit export list for the
  symbols the stub/launcher resolve by name; rpath `$ORIGIN` (or `AppRun`'s `LD_LIBRARY_PATH`).
- Game half: nxrecomp lifts into `<data>/cache/build/lift`; Zig (`linux-x64`) compiles the units and links
  `xc3_boot` against `libxc3_rt.so`; the build stamp lives in both halves and the stub refuses mismatches.
- Scripts: `tools/build/build-linux.py` builds the Linux release from an existing `libxc3_rt.so` build, the
  published Linux harness and (optionally) the Linux Tauri launcher; `tools/setup/xc3_setup.py` is the engine on
  both platforms. The AppImage glue lives in `tools/build/linux/`.
- Host packages for a local Linux build: clang/LLD, CMake, Ninja, pkg-config, SDL3's X11/Wayland build headers
  (`libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxtst-dev libwayland-dev
  libxkbcommon-dev`), `libasound2-dev libpulse-dev libpipewire-0.3-dev` (SDL3 audio; without them the game gets
  the silent null sink), `libudev-dev libusb-1.0-0-dev` (SDL3 HIDAPI gamepad enumeration; without them controllers
  such as the Steam Controller are not detected), `libvorbis-dev libogg-dev libvpx-dev`, `zlib1g-dev`, `pkg-config`;
  for the Tauri launcher:
  Rust, Node.js and `libwebkit2gtk-4.1-dev libgtk-3-dev librsvg2-dev libssl-dev`.
- CI: `.github/workflows/release.yml` runs the Python/CI checks and builds/runs `nxrt_tests` **before** building
  `libxc3_rt.so`, the harness, launcher and AppImage, then verifies the AppImage unpacked as RecompLauncher runs it
  (Windows ZIP is built beside it on release builds); `.github/workflows/cpp-build.yml` adds a Linux C++/CMake build
  and `nxrt_tests` job on pushes and pull requests. No game data in CI. Both Linux jobs run on `ubuntu-22.04` with
  clang-18/LLD (from apt.llvm.org when the runner has no clang-18), CMake 3.31, Node 22, Rust and .NET 10, so the
  shipped binaries keep the glibc 2.35 baseline.

## 7. AppImage packaging

AppDir layout:

```
AppRun                                 sets APPDIR-relative paths, LD_LIBRARY_PATH, WebKit env; dispatches CLI/launcher
Aionios                                root CLI wrapper (forwards to AppRun; RecompLauncher unpacked program)
recomplauncher.json                    Easy Setup manifest read from the AppImage root by RecompLauncher
usr/bin/Aionios                        Tauri launcher (Linux)
usr/share/aionios/engine/              xc3_setup.py, shader tools, mod tools, config templates, stub sources/sites
usr/share/aionios/runtime/             libxc3_rt.so + xc3_rt.map
usr/share/aionios/tools/python/        bundled relocatable Python 3.12 with capstone, lz4, zstandard, nxrecomp
usr/share/aionios/tools/spirv_harness  self-contained .NET linux-x64 shader translator; spirv-val next to it
usr/share/aionios/licenses/            project and third-party licences
usr/share/applications/aionios.desktop, usr/share/icons/...
```

- `appimagetool` (run in the container) produces
  `xc3/build/package/Aionios-Native-v<ver>-Linux-x86_64.AppImage`; the packaging script runs the existing
  private-content check first so no dump content can slip in.
- RecompLauncher reads `/recomplauncher.json` straight from the SquashFS image, unpacks the image into a plain
  folder and runs its `AppRun` (or the root `Aionios` CLI wrapper for local Developer builds), with `{data}` in
  `RECOMPLAUNCHER_DATA`. The manifest lists `Aionios.exe` plus the Linux AppImage/`Aionios` programs, the Linux
  glibc/Vulkan requirements and `{data}/prepare.done` as the completed-build marker; the setup engine validates
  the exe and `nxrt.ini` before writing that marker. `tools/tests/test_linux_packaging.py` and the release job's
  unpacked-AppImage smoke step guard these contracts.
- No game data, no shader cache, no keys. The AppImage embeds an update URL or not only after review; the
  current release flow is a manual upload.
- AppImage runtime notes: FUSE on the host, with `--appimage-extract-and-run` documented as the fallback;
  host supplies the Vulkan 1.3 driver and the desktop session. Verify whether `webkit2gtk-4.1` and its helper
  processes can be bundled reliably; if not, document the one host package or provide a fallback shell.
- Steam Deck / Steam Machine: launch from Desktop Mode or add the AppImage to Steam; verify Gamescope HDR,
  fullscreen, controller and suspend/resume. Saves and settings stay in the writable data folder across
  AppImage replacements.
- Licence compliance: the GPL-3.0 source and third-party notices ship inside the AppImage (already tracked).

## 8. Phases and exit criteria

| Phase | Deliverable | State |
|---|---|---|
| 0. Spike | Container; nxrecomp lift on Linux; `libxc3_rt.so` + `nxrt_tests`; ELF `xc3_boot` link; harness `linux-x64`; ABI choice | Done: lift/compile/link, harness translation and headless boot verified |
| 1. OS layer | POSIX memory, threads/fibers, sync, files, clocks, diag; tests | Done: `nxrt_tests` Linux groups pass (Windows-only host cases skipped with reasons) |
| 2. Graphics, audio, input | SDL3 window/surface, Vulkan device, present, frame limiter, F1 overlay; audio output; input; telemetry; Linux backend decisions | Headless Vulkan replay/audio/frames verified; windowed/F1/HDR/Deck validation remains |
| 3. Engine, tools, packaging | Platform-aware `xc3_setup.py`; bundled Python/harness/`spirv-val`; Zig `linux-x64`; AppImage build; launcher port | Done and verified with the real `.nup` on Bazzite (`prepare` + `play --headless`) |
| 4. Validation and docs | Bazzite full run; Steam Deck and Steam Machine runs; scripted comparisons; docs and CI | Bazzite desktop headless verified; Steam Deck/Machine and interactive checks pending |

## 9. Verification

- Unit: `nxrt_tests` groups on Linux (CPU-only) in CI, plus the existing `tools/tests` Python suite.
- Integration: headless scripted runs with the player's own dump (`NXRT_PLAY_SELFTEST`, `XC2_PRESS`,
  `NXRT_NVN_SHOT_FRAMES`), shader `prepare`, `settings_smoke.py`, `render_bench.py` adapted to Linux paths;
  compare frames and render-thread time against a Windows baseline where available.
- Machine matrix: Bazzite desktop first (full `prepare` → play), then Steam Deck (SteamOS/Gamescope, Deck
  controls, HDR OLED), then Steam Machine. Record GPU/driver and what was and was not verified, as in
  [RENDERER-VALIDATION.md](RENDERER-VALIDATION.md).
- Acceptance: AppImage `prepare` from `.nup` to playable, every F1/launcher option present, each feature in
  section 4 either working or marked unavailable on Linux with a reason (none silently removed), saves and
  settings interchangeable with Windows, and the invariants scripts passing.

## 10. Risks and unknowns

| Risk | Impact | Mitigation |
|---|---|---|
| Lifted code / nxrecomp relies on Windows or MSVC-only behavior | Blocks link or boot | Phase 0 spike compiles the lift and links before the runtime port starts |
| C++ ABI between Zig-compiled lift and clang-built runtime | Crashes, subtle corruption | Keep the boundary C-compatible; pick one standard library; test early |
| `fiber_hle` / thread/TLS semantics differ from Win32 | Timing bugs, hangs | Dedicated tests; port the existing watchdog and starvation guards |
| Fault-driven lazy commit via `SIGSEGV` | Guest memory faults mishandled | Reuse the memory tests; validate address layout on Linux |
| NVIDIA DLSS/SL-ngx availability on Linux and DLSS Frame Generation validation | DLSS/DLAA/DLSS-G need the player-built NGX provider and an RTX card; DLSS-G needs a second graphics queue and SDR output | Build `sl-ngx` on the player's PC from NVIDIA's SDK, hide DLSS on non-NVIDIA devices, keep FSR frame generation offered (FSR 4 automatically on Radeon RX 9000 with a player-built provider, FSR 3 elsewhere); validate DLSS/DLAA and the sl-ngx presenter on an RTX card |
| HDR on X11 / Wayland / Gamescope differs | HDR broken on some sessions | SDR fallback; test Plasma Wayland and Gamescope separately |
| WebKitGTK bundling in AppImage | Launcher fails on minimal hosts | Prove in Phase 0/3; bundle or document the single host dependency |
| Steam Deck performance and 16 GB RAM | Frame rate below target | Measure after parity; LTO and the Linux profile once the release build has Clang 23 |
| Case-sensitive filesystem breaks mod lookups | Mods fail on Linux only | Normalize lookup matching in the Python overlay tools; add tests |
| Single-instance / 25 s release timing differs on Linux | Relaunch fails | Verify maps/files release with the existing shutdown path |

## 11. Repository rules and doc changes

- No new top-level tree: build files stay under `tools/build/`, docs here, launcher changes under `launcher/`.
- Every edit under `third_party/fefw-recomp/` is listed in
  [MODIFICATIONS.md](../third_party/fefw-recomp/MODIFICATIONS.md) (GPL notice).
- The user's dump path is never written into tracked files, scripts or logs committed to the repository.
- When the port lands, update [BUILD.md](BUILD.md), [ENVIRONMENT.md](ENVIRONMENT.md),
  [QUICKSTART.md](QUICKSTART.md), [SETTINGS.md](SETTINGS.md), [TROUBLESHOOTING.md](TROUBLESHOOTING.md),
  `README.md` and [tools/setup/README.md](../tools/setup/README.md), and update the implementation status above.
- Invariants stay enforced by `python tools/ci/check_invariants.py` and `python tools/ci/check_links.py`, with
  `check_package_private.py` run over the AppImage payload.
