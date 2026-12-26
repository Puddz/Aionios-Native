> [!WARNING]
> **AI is used heavily in this project.** I use AI tools to write code, investigate bugs, run tests and draft
> documentation. Mistakes can slip through. Please back up your saves before trying a new build.

# Aionios Native

A native Windows port of *Xenoblade Chronicles 3 – Nintendo Switch 2 Edition*. Your PC translates the game's
ARM64 code to C++ ahead of time, compiles it for x86-64 and renders the game's graphics through Vulkan.

**[Download the latest Windows release](https://github.com/Puddz/Aionios-Native/releases/latest)** ·
[Quickstart](docs/QUICKSTART.md) · [Settings](docs/SETTINGS.md) ·
[Troubleshooting](docs/TROUBLESHOOTING.md) · [Report a bug](docs/BUG-REPORTS.md)

> [!IMPORTANT]
> **Bring your own copy of the game.** The repository and releases contain no game code, assets or keys.
> The tools do not decrypt anything. Your PC builds the playable program and shader cache from your own dump.

## Highlights

### Edit the HUD in the game, like in World of Warcraft

Press **F1**, then **Display**, then **Edit HUD**. Every part of the HUD gets a frame on top of the running game. Drag it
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
| System | Windows 10 or 11 (64-bit), a Vulkan 1.3 graphics card and current drivers |
| Memory and storage | 16 GB of RAM (24 GB or more recommended) and about 45 GB of free disk space |
| First build | Internet access to download the Zig compiler from ziglang.org (about 100 MB) |

1. Download `Aionios-Native-v<version>-Windows-x64.zip` from the [releases page](https://github.com/Puddz/Aionios-Native/releases/latest)
   and extract it to a folder with enough free space.
2. Run `Aionios.exe`, choose your `.nup` and press **Build**. The first build unpacks about 32 GB, compiles the game
   and translates roughly 29,000 shaders. If you close the launcher, **Build** resumes where it stopped.
3. Press **Play**. Press **F1** in game to adjust the display, graphics and controls. **Restart** at the top of that menu applies
   the choices that need a new start.
4. **Create desktop shortcut** in the launcher makes a shortcut that starts the game directly. Hold **Shift** while you open it to get the
   launcher instead.

Using [RecompLauncher](https://github.com/elripalda/RecompLauncher)? Add the game, pick your `.nup` when prompted
and press **Play**. It runs the same setup.

Your saves live in `recompdata\save` and logs in `recompdata\logs`. When updating, extract the new release over
the existing install. The next launch rebuilds what changed. The `.nup` is only needed for the first build: updates
use the files unpacked in `recompdata\cache\game`, so you can move it off this PC (keep a copy of it). See the [package guide](tools/build/PACKAGE-README.txt)
for more details.

## Features

### Display and graphics

- Choose a monitor, window mode, resolution up to 4K, field of view, HDR, V-sync and a frame limit from 30 to 240 FPS.
- Play at **16:9, 16:10, 21:9 or 32:9**. Keep the HUD and menus centred at their original proportions or stretch them. With a centred HUD, the battle Arts palette can sit in the screen's corner. Films keep their 16:9 shape on a wide display.
- **Edit HUD** (F1, Display): move, resize, fade or hide each part of the HUD and each panel of the game's menus, [as shown above](#edit-the-hud-in-the-game-like-in-world-of-warcraft). Sliders for the size of the battle display and its two sides are there too.
- Choose the built-in temporal upscaler, NVIDIA DLSS/DLAA, AMD FSR 3.1 (any card) or AMD FSR 4 (Radeon RX 6000 and
  newer). On RTX 40-series and newer cards, enable frame generation full-time or only when needed. The launcher
  downloads NVIDIA's and AMD's files on request.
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

- Play as the hero travelling with your party, in the field and in battle, also in Future Redeemed (**Play as heroes**, off by
  default).
- Play the Event Theater's scenes one after the other, to the end of a chapter or of the whole list (**Event Theater in sequence**).
- Play the Arts of a Chain Attack at 2x or 4x speed while you hold X, or always as fast as your PC can (**Chain Attack animations**, off by default).
- Keep walking at full speed while your character attacks in Heroes' Vault (**Steady walking in Heroes' Vault**, off by default).
- Use dumps (`.bin`) of your own amiibo figures: put them into `recompdata\amiibo`, choose one under **amiibo file** and open the main menu,
  System, amiibo.
- Leave from the game's own menus: **Quit Game** at the end of the title screen's list, **Return to Desktop** under System in the main menu.
- Import Switch saves and keep automatic save backups.
- Choose the game's language in the launcher, or let it follow Windows.
- Manage mods in `recompdata\mods`. A mod folder can hold game files that replace the game's own (models, textures, menu
  pictures, data), code patches (`.ips`, `.pchtxt`) and cheat lists. Models made for the Switch 1 version are converted
  when the game starts. Code patches are built into the game when you press Play, in under a minute, because a recompiled game cannot
  be patched while it runs. Tried with Unburger SW2 0.6.0. See
  [What a mod folder can hold](docs/SETTINGS.md#what-a-mod-folder-can-hold).
- Enable [Heroes' Vault](docs/HEROES_VAULT.md) in the launcher's advanced settings to start missions directly
  with a separate save.
- Cheats, off until you agree in the F1 menu's **Cheats** tab: EXP, class EXP and gold rates for battles (0x to 10x),
  meals that last up to 10 times as long, less or no damage, no fall damage, Arts, Talent Arts and Chain Attacks that are always ready or fill faster, more from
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

The shader cache comes from the game's own archives: see [tools/shader/cache/README.md](tools/shader/cache/README.md).
The full build and the release package: [docs/BUILD.md](docs/BUILD.md).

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
| [weile10000/xc2-ns2-recomp](https://github.com/weile10000/xc2-ns2-recomp) | This port began as a fork of the XC2 project (GPL-3.0-or-later) and uses its boot code and build tools |
| [drakolordx7/nxrecomp](https://github.com/drakolordx7/nxrecomp) | Static ARM64 to C++ recompiler |
| `Goldoire/fefw-recomp` | Switch runtime and NVN/NVN2 to Vulkan renderer, preserved through the XC2 fork after the upstream repository was removed |
| [oakosb/xc3-ns2-recomp](https://github.com/oakosb/xc3-ns2-recomp) | Reference and adapted work on transform feedback, shader extraction and translation, volume rendering, controller icons and display support |
| KazimeirzOdnowiciel | Particle shader fix shared through [MorpheusCode117/xc3-ns2-recomp](https://github.com/MorpheusCode117/xc3-ns2-recomp) and oakosb's fork |
| Ryujinx (MIT) | Maxwell shader translator used by `spirv_harness` |
| [seedds/nxnative](https://github.com/seedds/nxnative) | Opus audio decoding and the XC3 Switch 2 profile used as a reference |
| [Three-Dola / RenHDrum](https://github.com/trzz1214/RenHDrum) | HD Rumble support (MIT or Apache-2.0) |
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
