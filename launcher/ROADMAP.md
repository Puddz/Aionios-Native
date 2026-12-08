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
| ✅ Window mode (windowed / borderless / exclusive fullscreen) | `controls.ini` `[display] window_mode` | borderless | XC3's factory default since `defaults_rev` 16; a file still on the old `windowed` default moves to borderless. Tested: each mode logs `window: <mode>, 2560x1440`; the 14 → 16 migration logs borderless |
| ✅ Monitor | `controls.ini` `[display] monitor` | main monitor | the launcher lists the monitors with their size. Tested on a one-monitor PC: 1 opens on it, 2 (missing) falls back to it. Not yet tried with two monitors |
| ✅ Frame-rate cap: 30 / 60 | `controls.ini` `[display] fps_limit` (`auto` = 60) | 60 | Tested: the frame-time log reads 60.0 fps with `auto` and 30.0 fps with 30. Unlocked waits for phase 3 |
| ✅ Audio volume | `controls.ini` `[audio] volume` | 100 % | slider. Tested: 0.5 → `xaudio2: opened … volume 0.50` |
| ✅ Audio device | `controls.ini` `[audio] device` | Windows default | the launcher lists the active output devices by name. Tested: a real name is used with no warning; a missing one falls back to the default with a warning |
| ✅ Speakers: stereo / 5.1 | `nxrt.ini` `[audio] channels` | stereo | Tested: the game opens its stream with 6 channels and the sink reopens at 6; stereo stays at 2 |
| ✅ Mute when in the background | `controls.ini` `[audio] mute_unfocused` | off | Tested by moving focus to the taskbar and back: `audio muted` / `audio unmuted` |
| ✅ Rumble on/off and strength | `controls.ini` `[pad] rumble`, `rumble_scale` | on, 100 % | strength is advanced. Tested: values reach the game (`pad rumble 0 x1.50`). Not yet felt on a controller |
| ✅ Stick dead zones | `controls.ini` `[pad] deadzone`, `right_deadzone` | 10 % | advanced sliders. Tested: values reach the game. Not yet tried on a controller |
| ✅ Button labels: Nintendo / Xbox | `controls.ini` `[pad] label_abxy` | Nintendo (by position) | Tested: the value reaches the game; with Nintendo the prompts read Ⓐ Confirm Ⓑ Back. Xbox layout not yet tried on a controller |
| ✅ Import a Switch save | launcher only | — | copies `bf3game*.sav`, `.tmb` and `bf3system00.sav` into `save/account/<user>/`, moving what was there to `save/backup-<time>`. Tested: a Switch 1 v1.3.0 save imported into an empty install loads in game at 60 fps |
| ✅ Minimise the launcher on Play | launcher only (`launcher.ini`) | on | Tested in the launcher: minimised while the game runs, restored when it exits |

## Phase 2 — supported, needs testing with XC3

These touch the picture or timing, so each was checked in a real run before it was offered.

| option | file / key | result |
|---|---|---|
| ✅ HDR on/off, peak brightness, paper white | `controls.ini` `[hdr] mode` (`auto` / `off`), `peak_nits`, `paper_white_nits` | the two levels are advanced. Tested with Windows HDR off: both modes give an SDR swapchain and the levels reach the game (`paper white 250 nits`, `peak 1000 nits`). **Still to do:** look at XC3's tone mapping and UI brightness on a screen with HDR on in Windows |
| ✅ DLSS model | `nxrt.ini` `[dlss] preset` (`default`, `K`, `J`, `L`, `M`) | advanced. XC3's own DLSS calls go through the same backend, so the model applies. Tested in the field at Performance: `model preset K`, 60 fps. DLSS has no sharpening (`[dlss] sharpness` is FSR 3's, which XC3 does not offer), so there is no sharpness option |
| ✅ Low latency (NVIDIA Reflex / AMD Anti-Lag 2) | `controls.ini` `[latency] mode` (`off`, `auto`, `boost`) | Reflex fought the 60 fps pacing at first (55 fps): XC3 is paced by its present interval, which Reflex was never told about. Fixed in the runtime (`lowlat_note_game_fps`); Reflex now gets a 16666 us interval and the field holds 60.0 fps with it on, as with it off |
| ~~GPU choice~~ | `nxrt.ini` `[gfx] gpu` | **not offered.** Tested on a PC with an RTX 4090 and an AMD integrated GPU: on the integrated GPU DLSS cannot start (Streamline needs an NVIDIA extension) and, with the built-in upscaler, AMD's driver crashes building XC3's pipelines (512 MiB of video memory). The runtime already picks the dedicated GPU, so the option would only offer a way to crash. `[gfx] gpu` stays in `nxrt.ini` for anyone who needs it |
| ✅ Texture filtering (anisotropy) | `controls.ini` `[display] anisotropy` (16, 8, 4, 2, off) | 16x stays the default. Tested in the field: 0 and 16 both hold 60.0 fps; on the city's angled floor at 1440p the difference is small |
| ✅ FPS counter | `controls.ini` `[fps] show` | Tested with an in-game screenshot: the counter is in the top left from the start (56 FPS / 17.8 ms on the title screen, as the frame log says). F10 still toggles it |
| ✅ Shader warm-up | `controls.ini` `[display] shader_prewarm` | advanced, on by default. Measured: start-up is the same (play mode at 1.9 s; the first frame is about 60 ms longer); with it off, loading into the field built 170 pipelines inside game frames, with it on none |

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
