# Launcher options roadmap

The order the launcher's settings should be added in, and why. The list was drawn up after looking at what other
Switch 1 and Switch 2 recomps and decomps put in their launchers. They were used for ideas only: every option here has
to make sense for *Xenoblade Chronicles 3 – Nintendo Switch 2 Edition* 3.0.0, and its defaults are chosen for this game
(60 fps is the baseline, not an upgrade).

What the launcher has today: resolution, render quality, upscaler (with DLSS downloaded on demand), V-sync, console
mode, language, and buttons that open the save, log and game-data folders.

## How to read this

- **Ready**: the runtime already reads the setting. The work is the launcher UI, a sensible XC3 default and a test.
- **Check**: the runtime has the setting, but nobody has tested it with XC3 yet.
- **New**: XC3-specific code has to be written first.

An option is done when it is in the launcher, written to the right file (`nxrt.ini` or `controls.ini`), listed in
`recomplauncher.json`, documented in `docs/SETTINGS.md`, and has been tested in a real run (a screenshot or a log line
that shows the effect).

## Phase 0 — groundwork (do first)

Nothing in this phase adds an option, but every later step is cheaper because of it.

1. ✅ **One settings table.** Describe each option once (key, file, choices, default, group, basic or advanced) and
   generate both the launcher's settings panel and the `settings` block of `recomplauncher.json` from it. Today the two
   are written by hand, so they can drift apart.
   *Done:* `launcher/settings.json`; `tools/build/gen_launcher_manifest.py` writes the manifest (checked against the
   RecompLauncher schema; `make-package.ps1` fails if it is stale) and the launcher builds its panel from the same file.
2. ✅ **Clean up `controls.ini`.** It still has leftovers from Metroid Prime Remastered (`[aim]`, `gun_drives_view`,
   suit/gun/ball glow and colour). Remove them, bump `defaults_rev`, and keep only what XC3 reads.
   *Done:* the game lists sections and keys it does not use (`kXc3Drop`); `defaults_rev` 15. Tested: a rev-14 file
   migrates without them (a `.bak` is kept) and a fresh file is written without them.
3. ✅ **Groups and an Advanced section.** Display, Graphics, Audio, Controller, Launcher. Advanced stays collapsed so
   the first screen stays short.
   *Done:* Display, Graphics, Game, Audio, Controller, Launcher; "Show advanced options" is remembered. Checked with
   screenshots of the panel with Advanced off and on.
4. ✅ **A settings smoke test.** A scripted run (`XC2_PRESS`, `NXRT_NVN_SHOT_FRAMES`) that starts the game with a given
   settings file and checks the log, so each option below can be tested the same way.
   *Done:* `tools/tests/settings_smoke.py` sets options through `Aionios.exe --set`, plays for a while, checks the log
   for expected lines and traps, and puts the settings files back. The runtime logs the window, frame cap and
   audio/pad settings it ended up with. First run on an installed build: pass.

## Phase 1 — small, safe, already supported

Options most players look for. Each is **Ready** and low risk.

| option | file / key | XC3 default | notes |
|---|---|---|---|
| Window mode (windowed / borderless / exclusive fullscreen) | `controls.ini` `[display] window_mode` (`windowed`, `borderless`, `exclusive`) | borderless | the most asked-for option in every launcher looked at |
| Monitor | `nxrt.ini` `[display] monitor` | primary | list the monitors by name |
| Frame-rate cap: 30 / 60 | `controls.ini` `[display] fps_limit`, `[nvn] present_interval_hz` | 60 | 30 is for weak PCs and laptops on battery. Unlocked waits for phase 3 |
| Audio volume | `[audio] volume` | 100 % | |
| Audio device | `[audio] device` | system default | list the devices by name |
| Speakers: stereo / 5.1 | `[audio] channels` | stereo | |
| Mute when in the background | `[audio] mute_unfocused` | off | |
| Rumble on/off and strength | `controls.ini` `[pad] rumble`, `rumble_scale` | on, 1.0 | |
| Stick dead zones | `[pad] deadzone`, `right_deadzone` | 0.1 | |
| Button labels: Nintendo / Xbox | `controls.ini` `[prompts] style`, `[pad] label_abxy` | follows the controller | |
| Import a Switch save | launcher only | — | copies `bf3game*.sav`, `.tmb` and `bf3system00.sav` into `save/account/<user>/`. A Switch 1 v1.3.0 save is known to load in 3.0.0 (v0.1.3). Back up what is there first |
| Minimise the launcher on Play | launcher only | on | restore it when the game exits |

## Phase 2 — supported, needs testing with XC3

These touch the picture or timing, so each needs a check on screen before it is offered. All are **Check**.

| option | file / key | why it waits |
|---|---|---|
| HDR on/off, peak brightness, paper white | `[hdr] mode`, `peak_nits`, `paper_white_nits` | XC3's tone mapping and UI brightness have to be looked at on an HDR screen |
| DLSS preset and sharpness | `[dlss] preset`, `sharpness` | DLSS works (Balanced at 57–60 fps). The presets need comparing in the field, not only on the title screen |
| NVIDIA Reflex | `[latency] reflex_limiter` | needs `sl.reflex`, which is already downloaded. Check it does not fight the 60 fps limiter |
| GPU choice (PCs with two GPUs) | `[gfx] gpu` | laptops with integrated + dedicated GPUs. Test that the game starts on each one |
| Texture filtering (anisotropy) | `controls.ini` `[display] anisotropy` | already 16x by default. Offer lower values for weak GPUs, and check XC3's open fields for shimmering |
| FPS counter | the F1 overlay | already in the overlay. The launcher only needs a "show at start" switch |
| Shader warm-up | `[display] shader_prewarm` | measure how long start-up takes against how much stutter it saves, now that saves load into the field |

## Phase 3 — needs XC3-specific work

Each of these is **New**. They are listed in the order that gives the most for the work.

1. **Gameplay shader coverage.** Not an option, but it comes first: a save loaded into the field used 429 shaders
   that are not in the cache yet. Collect them across several areas so phase 2 can be tested without stutter.
2. **Skip intro / boot logos.** The `[tweaks] skip_intro` / `skip_boot_logos` keys exist, but the code behind them
   (`play_fastboot.cpp`) skips Metroid Prime Remastered's opening, not XC3's. XC3's own boot sequence has to be found in `main`. The movies are in `subsdk0`, which XC3 shares with XC2.
3. **120 fps and unlocked.** The game steps its logic by the clock (measured: subtitles keep time at 30 and 60), so
   higher rates may work. Check battles, cutscenes, physics and UI animation at 120 before offering it. Offer it as
   Advanced and keep 60 as the default.
4. **DLSS frame generation.** The runtime has `[dlss] frame_gen`, but it was never run on XC3. It needs a HUD-less
   colour target from the game (`frame_gen_hudless`), which means finding XC3's UI pass first.
5. **Ultrawide and field of view.** The runtime can centre a 16:9 UI on a wider screen. XC3's camera and its
   full-screen effects have to be checked at 21:9, and an FOV setting needs the game's camera code found.
6. **Mods.** `tools/mods/exefs_patch.py` can already apply patches and cheats. A launcher page would list mods in
   the data folder, with an on/off switch for each. Wait until the build is stable, so bug reports are not caused by mods.

## Not planned

- **Bundling NVIDIA files.** DLSS files keep being downloaded on demand from NVIDIA's own release, by choice.
- **Settings copied from another recomp's defaults.** Every default here is picked for XC3 NS2.
