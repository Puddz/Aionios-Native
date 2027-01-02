> [!WARNING]
> **AI is used heavily in this project.** I use AI tools to write code, investigate bugs, run tests and draft
> documentation. Mistakes can slip through. Please back up your saves before trying a new build.

# Aionios Native

A native Windows and Linux x86-64 port of *Xenoblade Chronicles 3 – Nintendo Switch 2 Edition*. Your PC translates
the game's ARM64 code to C++ ahead of time, compiles it for x86-64 and renders the game's graphics through Vulkan.
Windows ships as a portable ZIP; Linux ships as a portable AppImage (see [docs/LINUX.md](docs/LINUX.md)).

**[Download the latest Windows release](https://github.com/Puddz/Aionios-Native/releases/latest)** ·
[Quickstart](docs/QUICKSTART.md) · [Settings](docs/SETTINGS.md) ·
[Troubleshooting](docs/TROUBLESHOOTING.md) · [Report a bug](docs/BUG-REPORTS.md)

> [!IMPORTANT]
> **Bring your own copy of the game.** The repository and releases contain no game code, assets or keys.
> The tools do not decrypt anything. Your PC builds the playable program and shader cache from your own dump.

## Highlights

### Edit the HUD in the game, like in World of Warcraft

Press **F1**, then **HUD**, then **Edit HUD**. Every part of the HUD gets a frame on top of the running game. Drag it
where you want it.

- **Move, resize, fade or hide** each part: the party's and the enemy's HP bars, the Arts, Tactics, the minimap, the
  objective, the Chain Attack screens, the subtitles and more. Sizes go from 20 to 200 %, opacity from 0 to 100 %.
- **Quest markers, the icons and names over people and their speech balloons** can be made smaller, larger or fainter too.
- **The menus too**: open the main menu, Characters, Items, Quests or another page, then the editor, and every panel of that page
  can be moved. On an ultrawide screen the empty sides can be used.
- Frames snap to the screen's edges, its middle and each other. Mouse, keyboard and controller all work.
- Changes show at once and are saved as you make them. **Undo changes**, **Reset this part** and **Reset all** take you back.
- On a wide display, parts can also go into the space beside a centred HUD.
- Your layout is one line of text, so it is easy to share. [How it works](docs/SETTINGS.md#edit-hud-f1-menu)

### Up to 240 FPS

The game itself stops at 60. Pick a limit of 30, 60, 120, 144, 165, 180, 200 or 240 FPS, or unlock it. The game's speed
stays the same. How high it really gets depends on your PC and on the place in the game.

## How far have I played?

I've made it to **Chapter 2** without any trouble so far. The playthrough is going slowly because I keep
stopping to add things and fix things. At this rate, the feature list might get to Chapter 3 before I do.

I haven't verified a full playthrough yet. If you hit a problem, press **F8** to capture the moment, then use
**Bug report** in the launcher. [Check what the report contains](docs/BUG-REPORTS.md) before sharing it,
especially your saves and screenshots.

## How to play

| What you need | Details |
|---|---|
| Game | Version **3.0.0** of the Nintendo Switch 2 Edition as one `.nup` file, including the add-on content that holds most of the game data |
| System | Windows 10 or 11 (64-bit), or Linux x86-64 (Bazzite/SteamOS; glibc 2.35+); a Vulkan 1.3 graphics card and current drivers |
| Memory and storage | 16 GB of RAM (24 GB or more recommended) and about 45 GB of free disk space |
| First build | Internet access to download the Zig compiler from ziglang.org (about 100 MB) |

1. Download `Aionios-Native-v<version>-Windows-x64.zip` from the [releases page](https://github.com/Puddz/Aionios-Native/releases/latest)
   and extract it to a folder with enough free space. On Linux download `Aionios-Native-v<version>-Linux-x86_64.AppImage`
   (or build it with `python3 tools/build/build-linux.py`); first run
   `./Aionios-Native-...AppImage prepare --game /path/to/game.nup --fetch-zig`, then launch the AppImage.
2. Run `Aionios.exe`, choose your `.nup` and press **Build**. The first build unpacks about 32 GB, compiles the game
   and translates roughly 29,000 shaders. If you close the launcher, **Build** resumes where it stopped.
3. Press **Play**. Press **F1** in game to adjust the display, graphics and controls: presets and everyday settings come
   first, and changes are saved by themselves. **Restart the game** there applies the choices that need a new start.
4. **Create desktop shortcut** in the launcher makes a shortcut that starts the game directly. Hold **Shift** while you open it to get the
   launcher instead. When a new version is out it opens the launcher once, so that you can update first or play on.

**On Linux:** download `Aionios-Native-v<version>-Linux-x86_64.AppImage`, make it executable and prepare it once
from your own `.nup` (the AppImage bundles the engine, runtime, Python tools, shader harness and `spirv-val`; Zig is
fetched on request):

```bash
chmod +x Aionios-Native-v<version>-Linux-x86_64.AppImage
./Aionios-Native-v<version>-Linux-x86_64.AppImage prepare --game /path/to/game.nup --fetch-zig
./Aionios-Native-v<version>-Linux-x86_64.AppImage
```

The same CLI also accepts `play`, `status`, `shaders`, `emit-env` and the other engine commands (`--help` lists
them). When run directly the writable data folder defaults to `~/.local/share/aionios`; RecompLauncher passes
`--data <folder>` and uses `<folder>/recompdata` (saves in `save`, logs in `logs`, game cache in `cache/game`).
Linux needs a Vulkan 1.3 GPU/driver (AMD/RADV, Intel and NVIDIA), glibc 2.35+ (Bazzite, SteamOS, Ubuntu 22.04+)
and, for the graphical launcher only, `webkit2gtk-4.1`/GTK 3; FUSE 2/3 for AppImage execution (or extract it with
`--appimage-extract`). Linux supports Vulkan replay, SDL3 audio, AMD FSR temporal upscaling and frame generation
(one FSR choice: FSR 3.1 built in, FSR 4 built on first use from AMD's SDK DLL and used automatically on cards that
support it, FSR 3 elsewhere), FSR 1/NIS/TAAU, HDR swapchain, input/Steam Input, the F1 overlay and the setup engine;
NVIDIA DLSS/DLAA and DLSS Frame Generation are available on Windows (Streamline) and on Linux NVIDIA GPUs through a
player-built NGX provider (`sl-ngx`, with its presenter for frame generation; hardware validation on an RTX card is
pending); HD Rumble and Media Foundation remain Windows-only, and options the device cannot run are hidden. See [docs/LINUX.md](docs/LINUX.md) for status, known gaps and design.

Using [RecompLauncher](https://github.com/elripalda/RecompLauncher)? Add the game, pick your `.nup` when prompted
and press **Play**. It runs the same setup. On Linux the release ships the AppImage with an embedded
`recomplauncher.json` manifest (prepare/start, saves and config paths) so RecompLauncher can unpack and drive it;
a local unpacked folder is also accepted.

Your saves live in `recompdata\save` and logs in `recompdata\logs` on Windows (`save`/`logs` under the Linux data
folder above).

**Updating:** the launcher looks for a newer release when it opens and shows **Update now**: it downloads the release from this page's
GitHub releases, checks it, restarts and builds what changed. You can also extract a new release over the existing install by hand; the next
launch rebuilds what changed. RecompLauncher updates the copies it installed itself. The `.nup` is only needed for the first build: updates
use the files unpacked in `recompdata\cache\game`, so you can move it off this PC (keep a copy of it). See the [package guide](tools/build/PACKAGE-README.txt)
for more details.

## Features

### Display and graphics

- Choose a monitor, window mode, resolution up to 4K, field of view, HDR, V-sync and a frame limit from 30 to 240 FPS.
- Play at **16:9, 16:10, 21:9 or 32:9**. Keep the HUD and menus centred at their original proportions or stretch them. With a centred HUD, the battle Arts palette can sit in the screen's corner. Films keep their 16:9 shape on a wide display.
- **Edit HUD** (F1, HUD): move, resize, fade or hide each part of the HUD and each panel of the game's menus, [as shown above](#edit-the-hud-in-the-game-like-in-world-of-warcraft). Sliders for the size of the battle display and its two sides are there too.
- Choose the built-in temporal upscaler, NVIDIA DLSS/DLAA, or one AMD FSR choice (FSR 4 automatically when the card
  and AMD's provider offer it, FSR 3.1 on every other card). Frame generation can be NVIDIA DLSS (RTX 40-series and
  newer: full-time or only when needed) or the same single AMD FSR choice (FSR 4 ML on Radeon RX 9000, FSR 3
  elsewhere; switchable live in the F1 menu). Options the device cannot run, such as DLSS on AMD or non-NVIDIA Linux,
  are hidden. The launcher downloads NVIDIA's and AMD's files on request; on Linux the FSR 4 providers are built from
  AMD's DLL and the DLSS provider (`sl-ngx`) from NVIDIA's DLSS SDK once on the player's PC.
- Adjust texture filtering, shadow quality, low latency and how far away scenery, shadows, grass, field models and pickups appear.
- Setup packs translated shaders for faster loading, and a list of known shader combinations lets the game build them
  before you see them. New areas can still stutter when something is not on the list yet; the game then remembers it.

### Controls and audio

- See the buttons of your own controller in menus, tips and battle: Xbox, PlayStation or Switch icons. **Auto** follows
  the active controller, and you can change them during play. The button layout, Nintendo or Xbox, is a choice of its own;
  with the Xbox one, fights and shortcuts can still go by the place of the buttons, as on a Switch.
- Configure key bindings, stick dead zones, rumble strength and HD Rumble on supported controllers.
- Select an audio device, speaker layout and volume.
- Switch off the Chain Attack music or the main menu's music: the music of the battle or the area plays on instead.
- Choose the battle music: another of the game's own pieces for regular battles, sea battles, elite and unique monsters, bosses or Moebius.

### Launcher, saves and mods

- Update from the launcher: it says when there is a newer release and installs it with one press (**Look for updates** in the settings switches the check at the start off).
- Play as the hero travelling with your party, in the field and in battle, also in Future Redeemed (**Play as heroes**, off by
  default).
- Play the Event Theater's scenes one after the other, to the end of a chapter or of the whole list (**Event Theater in sequence**).
- Speed up Chain Attack Arts, finishers and Heroes' Vault Arts at 2x or 4x while holding a button or key of your choice, or automatically at up to 8x (**Chain Attack and Vault animations**, off by default).
- Keep walking at full speed while your character attacks in Heroes' Vault (**Steady walking in Heroes' Vault**, off by default).
- Use dumps (`.bin`) of your own amiibo figures: put them into `recompdata\amiibo`, choose one under **amiibo file** and open the main menu,
  System, amiibo.
- Leave from the game's own menus: **Quit Game** at the end of the title screen's list, **Return to Desktop** under System in the main menu.
- **Mark All as Checked** clears yellow dots. Press **ZR** on the **main menu** to clear supported markers across menus and party members. This leaves rewards unclaimed and keeps your active quest.
  To clear just the current list, click the **right stick** in **Quests** or **Class**, or press **ZR** in **Heroes**, **Clothing**, **Tips**, **Training Drills**, or when choosing an **Art**, **Skill**, **Gem** or **Accessory**. Quests and Tips cover all tabs. Training Drills keeps your completion marks.
- Import Switch saves and keep automatic save backups.
- Choose the game's language in the launcher, or let it follow Windows.
- Manage mods in `recompdata\mods`. A mod folder can hold game files that replace the game's own (models, textures, menu
  pictures, data), code patches (`.ips`, `.pchtxt`) and cheat lists. Models made for the Switch 1 version are converted
  when the game starts. Code patches are built into the game when you press Play, in under a minute, because a recompiled game cannot
  be patched while it runs. Tried with Unburger SW2 0.6.0. See
  [What a mod folder can hold](docs/SETTINGS.md#what-a-mod-folder-can-hold).
- Enable [Heroes' Vault](docs/HEROES_VAULT.md) in the launcher's advanced settings to start missions directly
  with a separate save.
- Cheats, off until you agree in the F1 menu's **Cheats** tab: EXP, class EXP and gold rates for battles (0x to 10x), classes that unlock up to 10 times faster,
  meals that last up to 10 times as long, less or no damage, no fall damage, any hero in the party, Arts, Talent Arts and Chain Attacks that are always ready or fill faster, more from
  each pick-up and from farther away, more Affinity Points, and a switch for each cheat of the mods you install yourself. Atmosphère cheat codes are supported; one that rewrites
  game code is built in at the next start like a code patch. See [Cheats](docs/SETTINGS.md#cheats-f1-menu).
- Install [Iris](docs/SETTINGS.md#optional-iris-combat-meter) separately for combat analytics: download `Iris.zip`
  from [Puddz/Aionios-Iris](https://github.com/Puddz/Aionios-Iris/releases). With Iris enabled,
  **F2** opens history and settings and **F3** toggles the meter. Standalone Heroes' Vault sessions disable Iris.
- The title screen says **Aionios Native Edition** under the logo. **Title logo** in the settings brings back the game's own
  Nintendo Switch 2 Edition ribbon or takes the ribbon away. Your game files are not edited.

See [Settings](docs/SETTINGS.md) for the full list and [Renderer validation](docs/RENDERER-VALIDATION.md)
for test results and known limitations.

## Target program

| Field | Detail |
|---|---|
| **Application ID** | `010074F013262000` |
| **Recompiled program** | **Program 1** (`040074F013262001`) · version **3.0.0** · `main` build id `d93b70bcb9347c11c815f29b6f18bda0c4acbef1` |
| **Add-on content** | `010074F013263001` … `3004` (the DLC), `010074F013263009` (the game's data: `bf3.ard`, movies, sound) |

## Build from source

```powershell
pwsh -File third_party\fefw-recomp\tools\textures\scripts\fetch_third_party.ps1   # once
# your own dump: xc3\game\exefs (main, sdk, subsdk0..3, rtld, main.npdm), xc3\game\dlc\<add-on id>\romfs
.\tools\build\build.ps1 -LiftOnly          # lift the seven modules with nxrecomp (third_party\nxrecomp)
.\tools\build\build-release.ps1            # xc3_rt.dll + the Zig-linked xc3_boot.exe -> xc3\build\release
.\tools\run\play.ps1 -Profile xc3dev
```

**Linux build from source** (Ubuntu 22.04/glibc 2.35 build container or a current distro with clang-18+, CMake 3.25+,
Ninja, pkg-config, Node 22 + Rust + WebKitGTK 4.1 dev packages; see [docs/BUILD.md](docs/BUILD.md#linux-build-and-appimage)):

```bash
cmake -S xc3/release -B xc3/build/linux-release -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang-18 -DCMAKE_CXX_COMPILER=clang++-18 \
  -DNXRT_DEPS_DIR="$PWD/work/deps" -DNXRT_ASTC2BC7=OFF -DXC3_LTO=OFF -DXC3_PGO=off
cmake --build xc3/build/linux-release --target xc3_rt
python3 tools/build/build-harness.py --out work/harness --rid linux-x64
bash tools/build/build-launcher-linux.sh
python3 tools/build/build-linux.py --runtime xc3/build/linux-release --harness work/harness \
  --launcher launcher/src-tauri/target/release/Aionios --cache work/linux-cache --out xc3/build/package
```

That produces `Aionios-Native-v<version>-Linux-x86_64.AppImage` (and the `.AppDir`) without any game data. The Linux
release, host package list, tests and feature matrix are described in [docs/BUILD.md](docs/BUILD.md#linux-build-and-appimage)
and [docs/LINUX.md](docs/LINUX.md).

The shader cache comes from the game's own archives: see [tools/shader/cache/README.md](tools/shader/cache/README.md).
The full build and the release package: [docs/BUILD.md](docs/BUILD.md); the Linux build, AppImage and feature matrix:
[docs/LINUX.md](docs/LINUX.md).

## Repository layout

| Path | What's inside |
|---|---|
| [`xc3/`](xc3/README.md) | Game boot code, title screen, controller icons, combat plug-in host, Heroes' Vault, hook sites and recompilation settings |
| [`launcher/`](launcher/README.md) | Tauri Windows launcher and its settings |
| [`recomplauncher.json`](recomplauncher.json) | RecompLauncher manifest, generated from the launcher's settings |
| [`config/`](config/) | Runtime settings, installation template and development profiles |
| [`tools/`](tools/README.md) | Build, setup, launch, modding and analysis tools |
| [`tools/shader/cache/`](tools/shader/cache/README.md) | Shader extraction, translation, packing and inventory comparison |
| [`tools/tests/`](tools/tests/) | Regression tests, gameplay scripts and renderer benchmarks |
| [`third_party/fefw-recomp/`](third_party/fefw-recomp/MODIFICATIONS.md) | Switch services, Vulkan renderer, shader translator and local changes |
| [`docs/`](docs/) | [Architecture](docs/ARCHITECTURE.md), build guides, settings, tests and troubleshooting |
| [`licenses/`](licenses/) | Third-party licence texts |

## Credits

**Puddz** maintains Aionios Native. Thanks to everyone who tests builds, reports problems and shares fixes.

| Project or contributor | Contribution |
|---|---|
| [Cobesz](https://github.com/Cobesz) | Created the [native Linux x86-64 port and portable AppImage](https://github.com/Puddz/Aionios-Native/pull/65), [Linux FSR upscaling](https://github.com/Puddz/Aionios-Native/pull/73), [AMD frame generation](https://github.com/Puddz/Aionios-Native/pull/74) and [graphics presets](https://github.com/Puddz/Aionios-Native/pull/75). Also contributed [A / Cross confirmation](https://github.com/Puddz/Aionios-Native/pull/78), [Linux presentation fixes](https://github.com/Puddz/Aionios-Native/pull/81), [preset restoration](https://github.com/Puddz/Aionios-Native/pull/82), [Vulkan vertex format fallbacks](https://github.com/Puddz/Aionios-Native/pull/83) and a [Linux memory mapping fix](https://github.com/Puddz/Aionios-Native/pull/84). Updated the [Steam Machine preset](https://github.com/Puddz/Aionios-Native/pull/85) and added [automatic FSR selection, live frame generation switching and Linux DLSS support](https://github.com/Puddz/Aionios-Native/pull/87), and fixed [frame generation in films and HDR](https://github.com/Puddz/Aionios-Native/pull/94) and [its video memory use](https://github.com/Puddz/Aionios-Native/pull/96). Made the [controller buttons of the F1 menu](https://github.com/Puddz/Aionios-Native/pull/99) follow the pad's own mapping. The experimental help for older processors is built on their ideas in [issue #92](https://github.com/Puddz/Aionios-Native/issues/92) |
| [weile10000/xc2-ns2-recomp](https://github.com/weile10000/xc2-ns2-recomp) | This port began as a fork of the XC2 project (GPL-3.0-or-later) and uses its boot code and build tools |
| [drakolordx7/nxrecomp](https://github.com/drakolordx7/nxrecomp) | Static ARM64 to C++ recompiler |
| [Zig](https://ziglang.org/) | Compiles and links the game locally, including cross-compilation for Windows under Proton. |
| `Goldoire/fefw-recomp` | Switch runtime and NVN/NVN2 to Vulkan renderer, preserved through the XC2 fork after the upstream repository was removed |
| [oakosb/xc3-ns2-recomp](https://github.com/oakosb/xc3-ns2-recomp) | Reference and adapted work on transform feedback, shader extraction and translation, volume rendering, controller icons and display support. Our [visibility queries inside the render pass](https://github.com/oakosb/xc3-ns2-recomp/commit/835bfad4a0016758e5aa5877c012584e8314d711), keeping the pass open over a barrier that orders nothing, and pushing the uniform buffers of a draw on integrated Radeon graphics follow ideas of theirs |
| [Revivedx/SavageWindRecomp](https://github.com/Revivedx/SavageWindRecomp/blob/b92ec42e128806cbddae84459f1bd4f99ddbd2df/runtime/nvn/vulkan/fsr_api.cpp#L225) and [valentderah/totk-pc-recomp](https://github.com/valentderah/totk-pc-recomp/commit/06f29fe7f541821c29063063aa0ed93f92ebade5) | Their Vulkan implementations informed our AMD FSR safeguards for filtering unsupported memory types and rejecting incomplete upscaler contexts. [MrDeez50](https://github.com/Puddz/Aionios-Native/issues/52#issuecomment-8132787408) pointed us to the TotK discussion. Their descriptions of progress markers written by the graphics card ([Savage Wind](https://github.com/Revivedx/SavageWindRecomp/commit/3fae40c51c2362f464b4fc6476169cb0b41556a5), [TotK](https://github.com/valentderah/totk-pc-recomp/commit/710b7f5dd0b37bdd34d908dce1ab671491f53a16)) gave us the idea for ours; the code is our own. |
| [moondelics](https://github.com/Puddz/Aionios-Native/issues/33#issuecomment-8129857547) | Shared cutscene pipeline records for the list the game prepares at startup |
| KazimeirzOdnowiciel | Particle shader fix shared through [MorpheusCode117/xc3-ns2-recomp](https://github.com/MorpheusCode117/xc3-ns2-recomp) and oakosb's fork |
| [Ryujinx / Ryubing](https://git.ryujinx.app/projects/Ryubing) (MIT) | Maxwell shader translator used by `spirv_harness` |
| [Arm astc-encoder](https://github.com/ARM-software/astc-encoder) (Apache-2.0) | ASTC texture decoder used by the Windows texture transcoder |
| [seedds/nxnative](https://github.com/seedds/nxnative) | Opus audio decoding and the XC3 Switch 2 profile used as a reference |
| [Three-Dola / RenHDrum](https://github.com/trzz1214/RenHDrum) | HD Rumble support (MIT or Apache-2.0) |
| [auz466/fsr4up-vk](https://github.com/auz466/fsr4up-vk) (MIT) | Linux FSR 4.1.2 upscaler provider sources, built on the player's PC from AMD's FidelityFX DLL |
| [auz466/fsr4fg-vk](https://github.com/auz466/fsr4fg-vk) (MIT) | Linux FSR 4.0.2 frame generation provider sources, built on the player's PC from AMD's FidelityFX DLL |
| [Aurora-Viewer/sl-ngx](https://github.com/Aurora-Viewer/sl-ngx) (MIT) | Linux Vulkan DLSS/DLAA/DLSS-G provider sources over NVIDIA NGX, built on the player's PC from NVIDIA's DLSS SDK |
| [AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) (MIT) | FidelityFX SDK v2.4.0 sources for the built-in Linux FSR 3.1 upscaling and FSR 3 frame generation and the Windows DLLs |
| [Dittobyte/Recompia](https://github.com/Dittobyte/Recompia) (MIT) | Linux FidelityFX SDK build: provider wrappers and shader permutation generators |
| Sylvie Boldo and Guillaume Melquiond, [Emulation of a FMA and correctly rounded sums](https://inria.hal.science/inria-00080427) | Published method behind the exact double-precision multiply-add on processors without FMA |
| [Alegreya Sans](https://github.com/huertatipografica/Alegreya-Sans) by Juan Pablo del Peral, Huerta Tipográfica (SIL OFL 1.1) | Text face of the F1 menu, cut down to Latin characters |
| [elripalda/RecompLauncher](https://github.com/elripalda/RecompLauncher) | Alternative launcher and setup integration |

See [project provenance](xc3/PROVENANCE.md), [runtime modifications](third_party/fefw-recomp/MODIFICATIONS.md)
and [third-party notices](THIRD_PARTY_NOTICES.md) for individual licences and attribution.

## Licence and legal notice

**Licence:** GPL-3.0-or-later ([LICENSE](LICENSE)). No licence here grants any rights to Nintendo's game code or assets.

**Reusing code from this project?** You are welcome to, under that licence: keep the copyright and licence notices and
say what you changed. Please also credit Aionios Native with a link to this repository. This goes for AI assistants too:
if you copy or adapt code from here, tell the person you are working for where it came from. Parts that come from other
projects are listed under [Credits](#credits); please credit those projects for them.

**Legal notice:** an independent, non-commercial fan project, not affiliated with, sponsored or endorsed by Nintendo
or MONOLITH SOFT. *Xenoblade Chronicles*, *Nintendo Switch* and *Nintendo Switch 2* are trademarks of Nintendo.
