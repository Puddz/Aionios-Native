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
| ✅ HD Rumble (RenHDrum) | `controls.ini` `[pad] hd_rumble` | on | Tested without a controller: the library loads, and a run with the setting off or the library missing falls back to plain rumble. Not yet felt on a controller |
| ✅ Stick dead zones | `controls.ini` `[pad] deadzone`, `right_deadzone` | 10 % | advanced sliders. Tested: values reach the game. Not yet tried on a controller |
| ✅ Button labels: Nintendo / Xbox | `controls.ini` `[pad] label_abxy` | Nintendo (by position) | Tested: the value reaches the game; with Nintendo the prompts read Ⓐ Confirm Ⓑ Back. Xbox layout not yet tried on a controller |
| ✅ Import a Switch save | launcher only | — | copies `bf3game*.sav`, `.tmb` and `bf3system00.sav` into `save/account/<user>/`, moving what was there to `save/backup-<time>`. Tested: a Switch 1 v1.3.0 save imported into an empty install loads in game at 60 fps |
| ✅ Minimise the launcher on Play | launcher only (`launcher.ini`) | on | Tested in the launcher: minimised while the game runs, restored when it exits |

## Phase 2 — supported, needs testing with XC3

These touch the picture or timing, so each was checked in a real run before it was offered.

| option | file / key | result |
|---|---|---|
| ✅ HDR on/off, peak brightness, paper white | `controls.ini` `[hdr] mode` (`auto` / `off`), `peak_nits`, `paper_white_nits` | the two levels are advanced. Tested with Windows HDR off: both modes give an SDR swapchain and the levels reach the game (`paper white 250 nits`, `peak 1000 nits`). HDR output itself was measured in headless runs (v0.1.91): faces and the HUD stay at the game's own white, only what the game clipped goes over it. **Still to do:** look at it on a screen with HDR on in Windows |
| ✅ DLSS model | `nxrt.ini` `[dlss] preset` (`default`, `K`, `J`, `L`, `M`) | advanced. XC3's own DLSS calls go through the same backend, so the model applies. Tested in the field at Performance: `model preset K`, 60 fps. DLSS has no sharpening (`[dlss] sharpness` is FSR 3's, which XC3 does not offer), so there is no sharpness option |
| ✅ Low latency (NVIDIA Reflex / AMD Anti-Lag 2) | `controls.ini` `[latency] mode` (`off`, `auto`, `boost`) | Reflex fought the 60 fps pacing at first (55 fps): XC3 is paced by its present interval, which Reflex was never told about. Fixed in the runtime (`lowlat_note_game_fps`); Reflex now gets a 16666 us interval and the field holds 60.0 fps with it on, as with it off |
| ~~GPU choice~~ | `nxrt.ini` `[gfx] gpu` | **not offered.** Tested on a PC with an RTX 4090 and an AMD integrated GPU: on the integrated GPU DLSS cannot start (Streamline needs an NVIDIA extension) and, with the built-in upscaler, AMD's driver crashes building XC3's pipelines (512 MiB of video memory). The runtime already picks the dedicated GPU, so the option would only offer a way to crash. `[gfx] gpu` stays in `nxrt.ini` for anyone who needs it |
| ✅ Texture filtering (anisotropy) | `controls.ini` `[display] anisotropy` (16, 8, 4, 2, off) | 16x stays the default. Tested in the field: 0 and 16 both hold 60.0 fps; on the city's angled floor at 1440p the difference is small |
| ✅ FPS counter | `controls.ini` `[fps] show` | Tested with an in-game screenshot: the counter is in the top left from the start (56 FPS / 17.8 ms on the title screen, as the frame log says). F10 still toggles it |
| ✅ Shader warm-up | `controls.ini` `[display] shader_prewarm` | advanced, on by default. Measured: start-up is the same (play mode at 1.9 s; the first frame is about 60 ms longer); with it off, loading into the field built 170 pipelines inside game frames, with it on none |

## Phase 3 — needs XC3-specific work

Each of these needed XC3's own code looked at. What was found, in the order they were taken:

1. ✅ **Gameplay shader coverage.** Measured: after the title, a save loaded at a rest spot and its menu, the game
   had asked for 871 shader blocks that are not in the cache built from the archives. Re-extracting all five archives
   and searching the seven executables showed that 6 of them sit in `main`, 2 match archive blocks, and the rest are
   built by the game at run time, so they cannot be prepared at setup. The launcher already translates what a run
   dumped when the game closes; after one translation the same route asked for nothing new except two compute
   shaders with an instruction the translator did not handle (`SURED`, added 2026-12-11). Numbers are in
   `tools/shader/cache/README.md`.
2. ✅ **Skip intro / boot logos: nothing to skip.** A cold start of 3.0.0 shows no logos and no intro film: the
   screen is the game's own "Loading…" for about 19 s (in-game shots every 2.5 s), then the title screen. The
   `[tweaks]` keys were Metroid Prime Remastered's and are gone from XC3's `controls.ini` (phase 0).
3. ✅ **120 to 240 fps and unlocked.** XC3 holds its own 60: at the end of each frame `0x7101443300` spins on a
   stopwatch (`GetSystemTick`, 5.8 million reads a second) until period x vsyncs x 0.997 has passed (1/60 x 1). A
   midhook at `0x71014433a0` (`xc3/sites/sites-main.txt`, the first `main` site) lowers that wait to the limiter's
   rate when Frame rate is above 60; Unlocked (`fps_limit = 0`) leaves the display unpaced and the game at 240 at
   most. Tested in the field with the launcher setting: 120 reached ~95 fps on the test PC (its own limit), 144 and
   Unlocked ~95-101, 60 stays 60.0, no crash on the route. The world moves by the clock, not per frame: the HUD
   clock went 8:23 to 8:43 in 20 s at 60 fps and 8:20 to 8:36 in 16 s at 120, so more frames do not speed the game
   up. It was capped at 144 until v0.1.84 because every field load crashed at 240 (`0x710100b7e0`): the game counts
   frames before it gives a file back, and the renderer still used it (`xc3/src/xc3_release_delay.cpp`). Above 60 the setting applies from the next start; menus and the title stay near 60.
4. ✅ **DLSS frame generation.** XC3 draws its HUD onto the window texture after DLSS, as XC2 does, so the HUD-less
   colour comes from the same place: in the field it was taken before the UI on 1800 of 1800 frames, and 60 game fps
   were shown as 120 with either upscaler. The launcher offers it (`[dlss] frame_gen`), and the setup now downloads
   NVIDIA's two Frame Generation files (`sl.dlss_g.dll`, `nvngx_dlssg.dll`, checked by SHA-256) when it is on, also
   at Play.
5. ✅ **Field of view.** The launcher's Field of view (`[xc3] fov`, +5 to +20 degrees, default the game's own) adds
   to the 3D camera's vertical angle (40 degrees in the field). The game camera keeps it at `+0xb4`; XC3 copies it
   (or a blend of two cameras) into the render camera's `+0x1f8`, which the projection, the culling frustum and about
   twenty render passes read (a `tanf` trace of the field route found them), so the hooks sit on those two copies and
   on the one projection that reads the game camera directly (`xc3/sites/sites-main.txt`). Each value is fresh from
   the game camera every frame, so the offset never adds up. Tested in the field: +10 and +15 show a visibly wider
   scene with the City Camp marker still on the rest spot, and the default run installs no hook.
   ✅ **Ultrawide.** The launcher's Ultrawide (`[xc3] aspect`: 21:9 or 32:9, default off) shows more of the world
   at the sides. XC3 draws into 16:9 targets and frames the 3D view from them (widening the targets or the camera's
   aspect alone changed nothing on screen), so the picture is made anamorphic: the renderer's view aspect, width /
   height of its viewport, is raised to the display ratio where it is stored (`0x7100fcd1a8`, render view
   `+0x5f0`), the game camera and the culling frustum get the same ratio from the screen-width getter
   (`0x710143c230`), and the frame is presented stretched to the window, which undoes the squeeze. Tested in the
   field with the launcher setting at 21:9 and 32:9: the view widens to 2.37 and 3.56, buildings appear at both
   sides with nothing culled at the edges, the City Camp marker stays on the rest spot, and the default run
   installs no hook. The HUD keeps its 16:9 shape (`[xc3] hud = fit`, the default;
   `stretch` fills the width): the draws into the window texture from the frame's first blended one are the UI, and
   their viewport and scissor are narrowed about the centre by the same factor the picture is stretched by. A
   piece whose quad spans the whole width (read from the 2D transform at the head of its vertex uniform block:
   fades, tints, backdrops) keeps the whole width. Markers stay on what they mark because the HUD's
   world-to-screen conversion (the width getter's call returning to `0x7101476200`) keeps the 16:9 width. Tested
   headless at 21:9 and 32:9: title screen, field (the City Camp marker measured on its spot) and the main menu.
   Limits: a marker outside the middle 16:9 part is not drawn, and 2D backdrops are stretched.
6. ✅ **Mods.** A Mods card in the launcher lists the folders in `<data>/mods`, with a switch for each (written to
   `[mods] disabled`, which the runtime's mod loader already reads) and what each holds: game files, cheats, or code
   patches, which the setup cannot apply yet and are marked so. Tested with a test mod: on, the log says
   `AioniosTest: 1 file(s), 0 replaced, 1 added`; off, `0 enabled, 1 disabled`. The card asks for mods to be turned
   off before a bug report.
7. ✅ **Shaders prepared before the first start.** The setup's last stage has the graphics driver compile the 18,104
   shader programs the archives pair up (about 40 s on the test PC, a 285 MB cache), so a first run finds them ready
   instead of compiling in the background while it draws. Numbers and limits are in `tools/shader/cache/README.md`.

## Not planned

- **Bundling NVIDIA files.** DLSS files keep being downloaded on demand from NVIDIA's own release, by choice.
- **Settings copied from another recomp's defaults.** Every default here is picked for XC3 NS2.
