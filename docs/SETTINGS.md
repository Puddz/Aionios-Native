# Settings: the two files, the two layers, and who maintains what

There are two settings systems in this build, and they are read by different code:

| file | who reads it | what it holds | gate |
|---|---|---|---|
| `nxrt.ini` | the runtime (`src/**`) | behaviour of the runtime: rendering switches, media, memory, fs | `config/keys.tsv` + `tools/ci/config_table.py --check` |
| `controls.ini` | the play layer (`src/gfx/play/**`) | the settings page: window, resolution, upscale, audio, HDR, input, the menu itself | `tools/ci/check_play_settings.py` |

`nxrt.ini` is documented key by key in `third_party/fefw-recomp/runtime/docs/CONFIG.md`. `controls.ini` is written by
the settings page and read back at start; it is not documented per key, which is why the symmetry check exists.

## The launcher's settings table

The options the launcher shows are described once, in `launcher/settings.json`: id, label, help, file (`main` is
`nxrt.ini`, `controls` is `controls.ini`, `launcher` is the launcher's own `launcher.ini`), `[section] key`, choices or a
slider, default, group and whether it is advanced. The launcher builds its panel from it and checks every value it
writes against it; `tools/build/gen_launcher_manifest.py` writes the same table into `recomplauncher.json` so
RecompLauncher shows the same options. To add an option, add a row there, rebuild the launcher, and test it with
`tools/tests/settings_smoke.py`. The order options are added in is in `launcher/ROADMAP.md`.

The in-game settings menu (F1) shows the same options under the same names, with the same choices, and reads and
writes the same keys: a change made in one shows in the other. The options kept in `nxrt.ini` are written by the menu
the moment they change (`card_ini_choice` in `play_ui.cpp`); the `controls.ini` ones by themselves in the side panel, and
with **Apply & Save** in the older window. When an option is added or its choices change, change both
`launcher/settings.json` and the card in `play_ui.cpp`: the side panel reads its settings from the same cards. The page a
new one stands on is in `kEntries` (`play_ui_pages.inl`), its short help in `play_ui_text.inl`.

Only in the menu, because they are tuning or need the game running: window size, key bindings, stick centre and outer
range, texture LOD bias, ASTC quality, the two GPU memory switches, the spatial
sharpener, HDR highlight boost, UI brightness and test patterns, the counter hotkey, the HUD editor (below), and the Cheats tab (below). Only in the
launcher: the output device list of this PC, and the launcher's own two options. In the launcher and the menu, but not in
RecompLauncher, which cannot list a player's files: the amiibo file (below). In neither:
`[xc3] no_aggro`, a developer switch for test runs (field enemies do not notice the party), set in `nxrt.ini` by hand.
`[xc3] grass_native`, a developer switch (on by default): `false` runs the game's own grass instance build, `check` runs both and compares them.

What the launcher offers today (`launcher.ini` is the launcher's own file):

| option | file | key | default |
|---|---|---|---|
| Window mode | `controls.ini` | `[display] window_mode` | `borderless` |
| Monitor | `controls.ini` | `[display] monitor` | `auto` (the main monitor) |
| Keep aspect ratio | `controls.ini` | `[display] keep_aspect` | `1` |
| Resolution | `nxrt.ini` | `[am] resolution` | `1920x1080` |
| Graphics preset | `nxrt.ini` | `[xc3] graphics_preset` | `custom`; `low`, `medium`, `high`, `ultra`, `steam_deck`, `steam_machine` (see below) |
| Frame rate | `controls.ini` | `[display] fps_limit` | `auto` (display refresh; the game keeps its own 60 fps lock unless a rate above 60 is chosen); `30`, `60`, `120`, `144`, `165`, `180`, `200`, `240`, `0` = unlocked (up to 240) |
| FPS counter; corner and detail (advanced) | `controls.ini` | `[fps] show`, `corner`, `detail` | `0` (F10 shows it), `top_left`, `1` |
| Iris combat analytics | `nxrt.ini` | `[xc3] iris` | `false` (off). Requires the separate trusted plug-in at `recompdata/mods/Iris.zip`. Restart after changing it. F2 opens Iris and F3 toggles the meter. |
| Iris controller shortcut | `nxrt.ini` | `[xc3] iris_pad` | `0`. Choose the controller buttons that open Iris. Takes effect on the next start. |
| Iris meter | `nxrt.ini` | `[xc3] iris_metric` | `0`. Choose the value shown on the compact meter. |
| Iris visibility | `nxrt.ini` | `[xc3] iris_visibility` | `2`. Choose when to show the compact meter. |
| Iris DPS mode | `nxrt.ini` | `[xc3] iris_dps` | `0`. Active DPS excludes pauses and Chain Attacks. It requires verified timing. |
| Iris history limit | `nxrt.ini` | `[xc3] iris_retention` | `100`. Keep this many ordinary battles per history. Favourites are exempt. Lowering this limit removes older entries. |
| Iris size | `nxrt.ini` | `[xc3] iris_scale` | `100`. Meter size in percent. |
| Iris opacity | `nxrt.ini` | `[xc3] iris_opacity` | `100`. Meter opacity in percent. |
| Iris horizontal position | `nxrt.ini` | `[xc3] iris_x` | `79`. Horizontal position in percent of the screen. |
| Iris vertical position | `nxrt.ini` | `[xc3] iris_y` | `13`. Vertical position in percent of the screen. |
| Iris fade delay | `nxrt.ini` | `[xc3] iris_hold` | `8`. Seconds before the meter fades after combat. |
| Iris bar colour | `nxrt.ini` | `[xc3] iris_colour` | `0`. Colour bars by character, class or role, or use one custom colour. |
| Iris custom red | `nxrt.ini` | `[xc3] iris_red` | `104`. Set the red channel of the custom bar colour. |
| Iris custom green | `nxrt.ini` | `[xc3] iris_green` | `238`. Set the green channel of the custom bar colour. |
| Iris custom blue | `nxrt.ini` | `[xc3] iris_blue` | `224`. Set the blue channel of the custom bar colour. |
| Field of view | `nxrt.ini` | `[xc3] fov` | `0` (the game's own; 5, 10, 15, 20 degrees wider) |
| Grass draw distance | `nxrt.ini` | `[xc3] grass_distance` | `1` (the game's own; 1.5, 2, 3, 4, 6, 8 times as far). 6 and 8 are meant for a fast PC. Changed in the F1 menu, it applies in the running game |
| Dense grass distance | `nxrt.ini` | `[xc3] grass_dense_distance` | `1` (the game's own 50 m; 1.25, 1.5, 2, 3, 4 times as far). The per-frame work on its plants runs as native code (`[xc3] grass_native`). 3 and 4 are slow: in testing 4 cost up to about 20 % of the frame rate on an RTX 4090 where there is a lot of grass. Changed in the F1 menu, it applies in the running game, standing still too; the far grass fills in over a few seconds |
| Field model draw distance | `nxrt.ini` | `[xc3] field_model_distance` | `1` (original), `1.25`, `1.5`, `2`, `3` or `4`. Applies live. 3 and 4 are meant for a fast PC. On Yzana Plains, 2x makes the machines appear within 200 m and disappear beyond 240 m instead of 100 m and 120 m. Other types of enemies and terrain have separate checks. |
| Smooth distant characters | `nxrt.ini` | `[xc3] far_animation` | `false`: the game's own way, where enemies and townspeople further than about 30 m away get only 6 to 10 poses a second and look choppy (large ones from further out). `true` gives everyone you can see the 30 poses a second of a near one; the pictures between are drawn by the game as always. Movement and timing are the same either way. Hardly any cost was seen with a few of them in view; a crowd on a slow processor was not measured. Applies live |
| Scenery draw distance | `nxrt.ini` | `[xc3] scenery_distance` | `1` (the game's own), `1.25`, `1.5`, `2`, `3` or `4` times as far. Rocks, trees, cliffs and buildings appear from further away and change to their detailed models sooner. Applies live. In testing 2 cost up to about 11 % of the frame rate, and 4 up to about 15 % and 300 MB of video memory on an RTX 4090; the inside of a distant cave can show darker than the haze around it |
| Shadow distance | `nxrt.ini` | `[xc3] shadow_distance` | `1` (the game's own), `1.25`, `1.5` or `2` times as far. The sun's shadows stay sharp further from the camera; in the game they turn into soft smudges past about 150 m. Subtle, best seen on sunny open ground. Applies live. In testing 2 cost up to about 3 % of the frame rate |
| Shadow quality | `nxrt.ini` | `[xc3] shadow_quality` | `1` (the game's own), `2` or `4` times as fine. Clean outlines in place of soft ones on the shadows of characters, scenery, lamps and fires, most visible at 1440p and above. Applies live. In testing 2 cost about 1 % of the graphics card's time and 4 about 8 % (0.3 ms a frame on an RTX 4090); 4 takes about 0.9 GB more video memory, and up to 3 GB on top with a longer shadow distance, which a card with less than 16 GB is not given |
| Pickup draw distance | `nxrt.ini` | `[xc3] pickup_distance` | `1` (the game's own 30 m; 1.5, 2, 3, 4 times as far). Changed in the F1 menu, it applies in the running game |
| Display aspect | `nxrt.ini` | `[xc3] aspect` | `16:9` (off), `16:10`, `21:9`, `32:9` |
| HUD aspect | `nxrt.ini` | `[xc3] hud` | `fit` (16:9 shape, centred); `stretch` |
| Arts palette position | `nxrt.ini` | `[xc3] arts_palette` | `hud` (with the HUD); `corner` (screen corners; 21:9 and 32:9 with a centred HUD) |
| Custom HUD layout | `nxrt.ini` | `[xc3] hud_custom` | `false`. `true` uses the layout made with **Edit HUD** in the F1 menu ([below](#edit-hud-f1-menu)); saving a change there turns it on |
| Combat UI size | `nxrt.ini` | `[xc3] combat_ui_scale` | `1` (the game's own size); down to `0.1`. The Arts, the panel on the left, the party's HP bars and the enemy's HP bar, each towards its own corner or edge of the HUD |
| Combat UI, left side and right side | `nxrt.ini` | `[xc3] combat_ui_left`, `combat_ui_right` | `0` (the normal place); `-0.5` to `0.5` of the HUD's width, above 0 towards the middle, below 0 towards the edge of the screen and never past it |
| Field UI, left side and right side | `nxrt.ini` | `[xc3] field_ui_left`, `field_ui_right` | `0` (the normal place); `-0.5` to `0.5` of the HUD's width, as above. Left: the party's HP bars, also in battle. Right: the minimap, the place and time, the gauge beside it, the enemy counter and the objective |
| V-sync | `nxrt.ini` | `[gfx] present_mode` | `mailbox` (Fast); `fifo` (On), `immediate` (Off) |
| Render quality, upscaler | `nxrt.ini` | `[upscale] render_quality`, `[dlss] upscaler` | `native` (100 % of the output's height), `ultra_quality` (77 %), `quality` (67 %), `balanced` (58 %), `performance` (50 %), `ultra_performance` (33 %), `console` (the game's own size); `taau` (built in); `dlss` (hidden on devices that cannot run it: NVIDIA RTX only; Windows uses Streamline, Linux the player-built NGX provider), `fsr` (one AMD FSR choice: FSR 4 when AMD's provider offers it on Radeon RX 6000/7000/9000 and some newest Ryzen iGPUs, FSR 3.1 automatically everywhere else; legacy `fsr3`/`fsr4` read as `fsr`), `bilinear`. FSR 4 disables auto exposure by default to avoid its intermittent black-frame bug |
| 3D scene scaling | `nxrt.ini` | `[xc3] scene_scaling` | `true` (as on the console: while the graphics card needs more than about 15 ms a frame, the game draws its 3D scene at 88 or 75 % of the size). `false` keeps the full size, with fewer frames a second where the card is the limit. Applies live |
| FSR sharpness | `nxrt.ini` | `[dlss] sharpness` | `0` (off) to `1`; only for AMD FSR |
| Hardware video decoding (optional 78 MiB download on next launch) | `nxrt.ini` | `[media] hwdec` | `off` |
| Frame generation | `nxrt.ini` | `[dlss] frame_gen` | `0` (off), `1` (NVIDIA DLSS, RTX 40 and newer; hidden on devices that cannot run it; Streamline on Windows, sl-ngx presenter on Linux and SDR output only), `dynamic` (DLSS only when needed), `fsr` (one AMD FSR choice: FSR 4 ML on Radeon RX 9000 when available, FSR 3 automatically elsewhere; legacy `fsr3`/`fsr4` read as `fsr`). NVIDIA Reflex stays off while `fsr` is chosen: the two cannot share the swapchain. Works with the default Fast (mailbox) V-sync and Auto low latency; changing it never switches the preset to Custom. Switching between a loaded backend and Off applies live in the F1 menu; a launcher change or crossing backends applies at the next start |
| DLSS model (advanced) | `nxrt.ini` | `[dlss] preset` | `default` |
| Frame pipelining (mirror capture) (advanced) | `nxrt.ini` | `[nvn] mirror_capture` | `auto` |
| Help for older processors (advanced, experimental; after a restart) | `nxrt.ini` | `[nvn] small_cpu_assist` | `false` |
| Texture filtering | `controls.ini` | `[display] anisotropy` | `16` |
| HDR (`auto`, `on`, `off`); peak and paper white (advanced) | `controls.ini` | `[hdr] mode`, `peak_nits`, `paper_white_nits` | `auto`, `0`, `0` (from the monitor) |
| HDR style, format, debanding (advanced) | `controls.ini` | `[hdr] style`, `format`, `deband` | `accurate`, `auto`, `1` |
| Low latency (`off`, `auto`, `on`, `boost`); frames ahead (advanced) | `controls.ini` | `[latency] mode`, `frames_ahead` | `auto`, `1` |
| Shader warm-up (advanced) | `controls.ini` | `[display] shader_prewarm` | `1` |
| Contrast, saturation, black level, gamma (advanced) | `controls.ini` | `[picture] contrast`, `saturation`, `black`, `gamma` | `1`, `1`, `0`, `1` |
| Console mode, language | `nxrt.ini` | `[am] operation_mode`, `[system] language` | `docked`, `auto` |
| Menu language | `controls.ini` | `[fps] menu_lang` | `en`; `zh` |
| Settings menu (F1) | `nxrt.ini` | `[xc3] f1_menu` | `panel` (default): the side panel, with the graphics presets and everyday settings on its first page. It saves what you change by itself. `window`: the older window in the middle of the screen. Both have the same settings, and the choice works at once. Each menu has a button at its top for the other one, and the panel also a row at the end of its first page |
| Side panel size | `nxrt.ini` | `[xc3] f1_menu_size` | `1` (default); `0.5` to `1.3`, in steps of 5% in the menus. The size of the F1 side panel: smaller shows more settings at once. Its text stays at about 12 pixels or more, so in a 720p window it stops at `0.75` (`0.95` in Chinese). With the mouse the new size comes when the slider is let go. The older window keeps its own size |
| Side panel background | `nxrt.ini` | `[xc3] f1_menu_background` | `0.95` (default, nearly solid); `0.1` (nearly clear) to `1` (solid). The text gets a dark edge when the game shows through. The Report page stays at least as solid as the default. The older window does not change |
| Remember battle tactics | `nxrt.ini` | `[xc3] remember_tactics` | `off` (default), `session` or `always`. Keep the tactics you choose between battles. This session forgets them when the game closes. Across sessions stores them in nxrt.ini for all saves, separately for each story. Off leaves the game's resets in place. The stored choices are `last_tactics` and `last_tactics_fr`. Enemy targets are chosen afresh. |
| Play as heroes | `nxrt.ini` | `[xc3] hero_leader` | `false`. `true`: ZL with L or R also switches to the hero travelling with the party, in the field and in battle. A save made while a hero leads loads anywhere, but on a console or in a version before this setting L and R cannot switch away from the hero: switch back to one of the six before taking a save there. In Future Redeemed it is the seventh member of the party. Switching works immediately. Restart after enabling this in F1 to load actions for ladders, climbable vines, ropes and supply drops from your own game. Mods that replace a hero's field motions take priority. The Hero battle panel setting controls the left side in combat. |
| Hero battle panel | `nxrt.ini` | `[xc3] hero_palette` | `tactics` (default) or `interlink`. With Play as heroes enabled, choose the left battle panel. Tactics works without holding ZL. Interlink pairs shows three levels. Press Up, Down or Left to start or take control of the top, middle or bottom pair when available. Control returns to the hero when the link or the battle ends. A manual leader change cancels the return. Hold ZL for Tactics. Future Redeemed uses Tactics. |
| Steady walking in Heroes' Vault | `nxrt.ini` | `[xc3] vault_steady_walk` | `false`: the game's own way, where your character stops for a moment whenever an auto-attack starts while you move. `true` keeps the speed. Only the character you lead, only while the stick is held; being hit still pushes you back |
| Chain Attack and Vault animations | `nxrt.ini` | `[xc3] chain_attack_speed` | `off` by default. Hold the speed-up button (next row) with `2x` or `4x` to speed up Chain Attack Arts, finishers (including Ouroboros Orders) and Heroes' Vault Arts. `skip` runs them automatically at up to 8x. All hits still play. Choices, auto-attacks and Vault upgrades stay at normal speed. To reach 2x, 4x or 8x your PC needs to render 60, 120 or 240 frames per second respectively. The frame limit lifts as needed, with about 60 frames shown per second. |
| Speed-up button | `nxrt.ini` | `[xc3] chain_attack_button` | `x`. The button to hold for `2x` and `4x`: `x`, `a`, `b`, `y`, `l`, `r`, `zl`, `zr`, `up`, `down`, `lstick`, `rstick`. The F1 menu names them as on the controller in use, the launcher and RecompLauncher as on a Switch controller. The button keeps its own job in the game: A held on after a Chain Attack puts the weapon away. +, - and the d-pad's left and right are left out: where you choose who attacks, they end the Chain Attack or change the character. A key, a mouse button or a spare controller button can be bound as well, in the F1 menu only ([below](#shortcuts-on-keys-and-controller-buttons-f1-menu)) |
| Event Theater in sequence | `nxrt.ini` | `[xc3] theater_sequence` | `off`. `chapter`: after a scene the next one you have unlocked plays, to the end of its chapter; `all`: to the end of the list. Hold X to skip to the next scene. To go back to the list, hold X and then B as well until the picture is black (or B alone as a scene ends) |
| Title logo | `nxrt.ini` | `[xc3] title_banner` | `aionios`: the ribbon under the title screen's logo says "Aionios Native Edition". `switch2`: the game's own "Nintendo Switch 2 Edition". `none`: no ribbon, and the logo as large as on the first Switch. Works in every language; a logo from a mod is left as it is |
| amiibo file | `nxrt.ini` | `[amiibo] file` | empty: a real figure through a Pro Controller on Bluetooth. Else the name of a file in `recompdata/amiibo`, see [amiibo from a file](#amiibo-from-a-file) |
| Save backups | `nxrt.ini` | `[fs] save_backups` | `true` |
| Volume, output device | `controls.ini` | `[audio] volume`, `device` | `1`, `default` |
| Speakers | `nxrt.ini` | `[audio] channels` | `2` |
| Chain Attack music, menu music (`false`: the battle's or the area's music plays on) | `nxrt.ini` | `[xc3] chain_attack_music`, `menu_music` | `true`, `true` |
| Battle music, for each kind of battle | `nxrt.ini` | `[xc3] battle_music_regular`, `_sea`, `_elite`, `_unique`, `_boss`, `_moebius` | `game` (the game's own); 22 pieces to choose from, listed in the launcher and in `runtime/docs/CONFIG.md`. Chain Attacks, some story battles and the Challenge Battles of some heroes keep their own |
| Mute in the background | `controls.ini` | `[audio] mute_unfocused` | `0` |
| Rumble, strength (advanced, 0 to 1) | `controls.ini` | `[pad] rumble`, `rumble_scale` | `1`, `1` |
| HD Rumble (RenHDrum) | `controls.ini` | `[pad] hd_rumble` | `1` |
| Dead zones (advanced) | `controls.ini` | `[pad] deadzone`, `right_deadzone` | `0.1`, `0.1` |
| Right-stick look sensitivity (advanced), invert right-stick Y | `controls.ini` | `[pad] look_sens`, `invert_y` | `1`, `0` |
| Mouse camera, mouse sensitivity (advanced) | `controls.ini` | `[mouse] camera_capture`, `stick_scale` | `1`, `8` |
| Button icons (menus, tips and battle; the sticks and the drawings of a controller stay as they are) | `controls.ini` | `[prompts] style` | `auto`; `switch`, `xbox`, `playstation`, `keyboard` (Switch icons) |
| Button layout | `controls.ini` | `[pad] label_abxy` | `0` (Nintendo, by position: the right button confirms, B on an Xbox controller); `1` (Xbox, by label: A confirms) |
| Buttons in combat (only for the Xbox layout) | `controls.ini` | `[pad] combat_by_position` | `0` (same as in menus); `1` (fights, Chain Attacks, shortcuts and Heroes' Vault by position, as on a Switch, menus by label) |
| Confirm button (non-Nintendo pads) | `controls.ini` | `[pad] confirm_a` | `0` (game default: the right button confirms, Xbox B / PlayStation Circle); `1` (bottom button confirms, Xbox A / PlayStation Cross, and the right one cancels, in menus, dialogs, the field and the F1 menus/on-screen keyboard — talking, interacting, picking up; combat, Chain Attacks and shortcuts stay by position and the Xbox/PlayStation button icons follow; Switch pads and keyboard/mouse are unchanged) |
| When the game starts | `launcher.ini` | `[launcher] minimize_on_play` | `1` (minimise the launcher) |
| Look for updates | `launcher.ini` | `[launcher] check_updates` | `1` (each time the launcher opens, and at most once an hour when the desktop shortcut starts the game); `0` (only with **Check for updates**). It asks GitHub for the latest release and sends nothing about you or your PC |
| Heroes' Vault (standalone) (advanced) | `launcher.ini` | `[launcher] show_vault` | `0` (the button is hidden) |

### Graphics presets

The graphics preset is a normal choice in the launcher, in the F1 Graphics page and in RecompLauncher (via
`recomplauncher.json`); its definition lives once in the `presets` block of `launcher/settings.json`.
`tools/build/gen_graphics_presets.py` validates it and generates the runtime table and the setup engine's fresh-install
seed table; CI runs its `--check`.

| preset | what it changes |
|---|---|
| Low / Medium / High / Ultra | Quality: render quality (`performance`, `quality`, `native`, `native`), texture filtering (2x, 8x, 16x, 16x), scene scaling and the XC3 draw distances/shadow quality, plus frame-generation-friendly `mailbox` present mode, Auto low latency and docked console mode. They never change the output resolution, fps limit, upscaler or frame generation. Ultra turns scene scaling off and raises the distances and shadow quality. |
| Steam Deck | On a handheld host: `1280x720` output, `handheld` mode, `16:10`, HUD fit, `console` render quality, 4x filtering, `30` fps cap, `mailbox` present mode, Auto low latency. On a desktop host the preset stays docked instead of selecting handheld. It leaves the upscaler and frame generation alone (a fresh install starts on built-in temporal). |
| Steam Machine | Leaves `[am] resolution`, `[xc3] aspect` and `[xc3] hud` untouched, so the TV's/PC's display setup stays as it is. Docked mode, `quality` render quality (67%), the game's default XC3 distances and shadow quality (no raised multipliers), 16x filtering, `60` fps cap, `mailbox` present mode, Auto low latency and AMD FSR (FSR 4 when available, otherwise FSR 3.1) as a suggested default. It leaves frame generation alone. |

Selecting a preset materializes its concrete values into `nxrt.ini` and `controls.ini`. `[xc3] graphics_preset` is
the user's marker; the runtime also keeps `[xc3] graphics_preset_applied` internally so a marker written by
RecompLauncher (which writes only the setting it changes) is materialized at the next start, while a concrete
preset-owned value edited afterwards (also from RecompLauncher) is detected at the next start and kept, with the marker
switched to `custom`. Changing any preset-owned option in the launcher or F1 menu after selecting a preset also
switches it to `custom`; choosing `custom` itself leaves the current concrete values alone.

Switching presets does not leave a previous preset's settings behind. `[xc3] graphics_preset_saved` (internal, not
shown in the launcher or F1) records the values the keys owned by the active preset had beforehand, encoded as
`config/section/key=value` entries separated by `;` (`~` means the key was absent). When the new preset does not own a
key the previous preset changed, that saved value is put back (or the key removed again): for example Steam Deck's
`1280x720`, handedness, 16:10, 30 fps cap and HUD fit return to the resolution, aspect, frame cap and HUD setting that
were in use before, while Ultra still applies its quality and frame-friendly pacing values (`mailbox`, Auto low latency,
docked). All presets own `am/operation_mode`, `gfx/present_mode` and `latency/mode`: only Steam Deck on a handheld host
can materialize `handheld`; every other preset and desktop host writes `docked` when a preset is applied. A manual
Custom `handheld` choice is left alone. `[dlss] upscaler` and `[dlss] frame_gen` are never preset-owned: Steam Machine
applies `dlss/upscaler = fsr` as a suggested default when selected, but it is not stored in the saved baseline and
changing the upscaler afterwards never turns the preset into Custom (other presets leave it alone). No preset changes
frame generation.
Keys with no saved baseline (fresh Steam Deck seeds and files written by older builds) return to the default from
`launcher/settings.json` only when a known previous preset owns them and their current value still equals that preset's
effective value. Values from Custom, or values that no longer match the previous preset, are preserved instead of being
matched against another preset (so a manually chosen 1280x720/30 fps setup survives selecting Ultra). Old defaults
(`fifo`, low-latency `off`, old Steam Machine fps `auto`, stale handheld, the old heavy Steam Machine draw/shadow
multipliers and its `taau` upscaler default) migrate once without switching to Custom; a manually chosen upscaler is
preserved. Console mode is under the Graphics group/page.
Switching to `custom` or editing a preset-owned option clears the saved baseline and keeps the concrete values as the
player's own.

On a fresh install (no `build.json`, `nxrt.ini` or `controls.ini`), the setup engine detects a Steam Deck
(`SteamDeck=1` or DMI product `Jupiter`/`Galileo`) or Steam Machine (DMI product containing `Fremont`) and writes that
preset's marker and values before the first start. Existing installs, and installs where a launcher already wrote
settings, are never seeded over.

The launcher also has a command line for scripts and tests: `Aionios.exe --data <folder> --get-settings`,
`--set id=value` (repeatable), `--import-save <folder>`, `--list-mods` and `--mod <folder>=on|off`. `Aionios.exe --check-update` prints
what the latest release is, `--update` installs it.

The Mods card writes `[mods] disabled` in `nxrt.ini`; the runtime's mod loader reads it and logs what each mod replaced.

### What a mod folder can hold

A mod is a folder in `recompdata/mods`, laid out as it would be for a console (`romfs/`, `exefs/`, `cheats/`, also under
`atmosphere/contents/<title id>/`, `contents/<title id>/` or `<title id>/`; the title id may be the Switch 1 version's). A
`romfs` folder is also found up to three folders down, as long as there is only one way to it. A download with several
variants to choose from has more than one: keep the folder of the variant you want and remove the others.

| part | what happens |
|---|---|
| `romfs/` | the mod's file is used instead of the game's file with the same path, also when that one is inside one of the game's archives (`bf3.ard`, the four of the DLC and the Switch 2 versions of those four): models, textures, menu pictures, data tables. The log of the session (`logs/play-*.log`, lines with `mods:`) names every file the game took from a mod. See [Mods made for the Switch 1 version](#mods-made-for-the-switch-1-version). |
| `exefs/*.ips`, `*.pchtxt` (code patches) | a recompiled game cannot be patched while it runs, so the setup builds the patch in: the next start of the game lifts and compiles the changed parts again (under a minute on the PC it was tried on) and says so. Taking the mod out or switching it off builds the plain game again the same way. New code a patch adds after the game's own (a code cave) must fit in the unused rest of the code's last page (about 2 KiB in 3.0.0); otherwise the start stops with a message naming the mod. |
| `cheats/<build id>.txt` | see [Cheats](#cheats-f1-menu). |

Tried with [Xenoblade 3 Unburger](https://github.com/rsc-pl/Xenoblade-3-Unburger) (Switch 2 edition, 0.6.0): unpack
it into `recompdata/mods/Unburger` so that `romfs` and `exefs` sit directly in that folder, and **set the game language to
Japanese** (Settings, Language): the mod replaces the Japanese text, and with another language the screen stays black, as
it does on the console. Checked in an automated run only (title screen and field text); not played through.

### Mods made for the Switch 1 version

Most mods for this game were made before the Switch 2 Edition. What becomes of their files:

| kind | what happens |
|---|---|
| models (`chr/**/*.wimdo`, `*.wismt`) | converted when the game starts. A model carries compiled shaders, and the Switch 1's do not run on the Switch 2's graphics chip, so the setup gives the model the shaders of the same model in your own copy of the game. The mod's folder is not changed; the results are in `cache/mods`. A model whose shaders match none of the game's is left out, and the game's own is shown. |
| textures (`chr/tex/**`) | used as they are, also in another size than the game's. |
| menu pictures (`menu/image/*.wilay`) | used as they are, but many are half as large as the Switch 2 Edition expects: icons come out small, and text can overlap them. For the buttons of an Xbox or PlayStation controller no mod is needed: that is the setting Button icons. |
| data tables (`*.bdat`) | used as they are. One made from an older version of the game can lack entries this version needs, and the game may stop. |

`logs/setup.log` says for each mod which models were converted and which files are not in this version of the game or are
older than its own. Checked in automated runs at Colony 9 and in a fight with published mods (hair, two whole outfits,
button icons), with textures made for the test and with a swapped model in Future Redeemed; not played through, and not on a
graphics card from AMD or Intel.

## Who maintains what

The settings page came in from a community pull request (PR #27). It is ours to maintain now; the author stays a
contributor, not a dependency. The split that keeps it maintainable:

| layer | files | owner | notes |
|---|---|---|---|
| settings schema: defaults, parse, save, factory migrations | `play_types.h`, `play_config.cpp` | us | plain C++, no GUI involved |
| settings page: cards, layout, bilingual text | `play_ui.cpp`, `play_ui_about.cpp` | shared, upstream first | new or changed UI is offered to the author as a PR where practical |
| host: apply, window, present, input capture | `play.cpp`, `play_engine.cpp` | us | this layer predates the settings page |
| rendering of the overlay: ImGui + HDR path, CJK font, DPI | `overlay.cpp`, `platform.cpp` | us, but the least proven | the area we would ask the author about first |

## Adding a setting (the five steps)

1. **Default**: the field and its factory value in `play_types.h` (`Settings`, the matching section struct).
2. **Parse**: one branch in `apply_fixed()` in `play_config.cpp` â€” `if (k == "name") return set_bool(&s->section.name);`.
3. **Save**: one `kv("name", ...)` in the same file's writer.
4. **Card**: one `card_toggle` / `card_choice` / `card_slider_*` in `play_ui.cpp`, with a Chinese and an English label.
   Live settings call `set_*_live(host, ...)`; the rest wait for **Apply & Save**.
5. **Gate**: `python tools/ci/check_play_settings.py` â€” a key that is parsed but never written (or the reverse) fails
   here, which is exactly the failure that makes a menu silently forget a value.

If the setting changes a default that existing files already hold, add a factory change instead of silently changing the
constant: `kRuntimeFactoryChanges` in `play_config.cpp` plus `kRuntimeFactoryRev`, so an old `controls.ini` moves once
and a value the player picked stays. The F10 counter hotkey was fixed that way (revision 3, `F2` â†’ `F10`).

If the setting is one the *runtime* must see too, it belongs in `nxrt.ini` as well: add the row to `config/keys.tsv`,
run `python tools/ci/config_table.py --emit`, and wire the play layer to it in `play.cpp` (see `upscale.mode`). Two files
holding the same concept is the one thing this design does not protect against; when it happens, say in both places which
one wins.

## Running the gates

```powershell
python tools/ci/check_invariants.py     # repository shape, no private paths and no game data
python tools/ci/check_links.py          # every relative link resolves
python tools/ci/config_table.py --check # nxrt.ini keys: documented, and every key the code reads is in the table
python tools/ci/check_play_settings.py  # controls.ini keys: read and written, never one side only
python tools/build/gen_graphics_presets.py --check  # preset table matches launcher/settings.json
```

## When the page misbehaves

- **A setting does not stick**: run `check_play_settings.py`; if it passes, the card is not calling `apply`/`set_*_live`.
- **A key none of the cards show**: it is a leftover in `controls.ini`; the parser keeps accepting it (`ALLOW` in the gate).
- **The menu renders but the picture does not change**: check whether the setting only applies at the next start (the
  first four display options do â€” the game builds its render targets once), then look at `nxrt.log` for the value the
  runtime reports.
- **The overlay is missing entirely**: the game still runs; `--gfx window` plus editing the two files by hand is the way
  back in. The settings page is not a single point of failure.

## Edit HUD (F1 menu)

F1, **HUD**, **Edit HUD** (in the older window under **Display**) puts a frame over each part of the game's HUD. Drag a frame to move the part, drag its corner (or
turn the wheel) to size it from 20 to 200 percent, right-click to hide it. The **Opacity** slider (or Ctrl and the wheel) fades the
part, from 100 percent (the game's own) to 0. Frames snap to the screen, the middle and each other; hold Shift to stop that.
**Field**, **Battle**, **Chain Attack**, **Menu** and **System** choose which frames are shown, so the battle parts can be placed while
standing in the field.
The keyboard and a controller work too; the small window lists their keys. Changes show in the game at once and are saved as you make
them. **Undo changes** goes back to how it was when you opened the editor.

The parts: the party's HP bars, the enemy's HP bar, Tactics with the left Arts, the Arts, the Sheathe prompt, the enemy counter,
the orange light in the lower left and lower right corner during a battle, the
minimap with the place and time, the gauge beside it, the objective with its button hints, the list of picked-up items, the
Auto-Sold notice, the shortcuts that show while ZL is held and the line of button hints under them, and under **System** the subtitles: those of scenes and films and of the party's talk in the field. While the
subtitles are selected the editor shows two sample lines in their place. In a film they stay on the film's picture. A part shows only
when the game shows it.

Three more parts under **System** stand over the world: the marker of a quest's destination with its distance, the icons over people with
their names, and the balloons with what people say. The game puts them where they belong, so they can be sized, faded and hidden but not moved. Their frames in the editor
hold samples; the real ones change along with them. A large quest marker comes in a little at the screen's edge, so that its distance
stays readable. The markers of rest spots and other places, damage numbers and other pop-ups stay the game's own.

**Chain Attacks.** Under **Chain Attack**: the Chain Orders to pick from, the chosen order with its Tactical Points and completion bonus, the
row of characters, the Arts, the damage with the gauge, the points of an attack and their bonuses, the special attack notice and the "End Chain Attack"
prompt. The party's and the enemy's HP bars are there too, since they stay on the screen. The gauge with the "Chain Attack" button of a normal
fight is a part of its own, under **Battle**. Some pieces move by themselves: the chosen order flies from the row of three to its own place, and to the
middle when it is complete, and the characters stand in the middle while an order is picked. They take your move along. The banners across the
whole screen and the cut-in pictures stay the game's own. The frames show while no Chain Attack runs; opened during one, the editor starts there.

**The menus.** Open the page you want to change in the game (the main menu, Characters, Items, Quests, ...), then the editor: it starts on
**Menu**, with a frame round each panel of that page. The editor works the panels out from what is on the screen, so every page has its
own; one that several pages share (the page's title, the button hints) moves on all of them. The characters, the moving background and
the picture of the map stay where they are, and so does what moves by itself, such as the picture that flies in with a page. A panel that
shows only now and then can be moved while it shows.

Each piece of a part is faded by itself, so what the game draws behind another piece shows through: in a faded gauge, for example, the
empty stretch is harder to tell from the full one.

The layout is kept as text in `nxrt.ini`, `[xc3] hud_layout`: `minimap -24 10 90, objective 0 0 100 50%, enemy_count 0 0 100 hidden`
is the part, how far it is moved right and down (the HUD is 1920 x 1080), its size in percent, then its opacity with a % sign when it
is not 100, and `hidden`. It is counted from where the sliders of the
Display page put the part, so the two work together. The panels of the menus follow under the game's own names for them, a slash between
them (`mnu102_cont01/mc_LeftAll -200 0 100` is the main menu's list); their numbers move and size the whole 1920 x 1080 plane the panel
is on, from its top left corner. To share a layout, copy that line.

## Shortcuts on keys and controller buttons (F1 menu)

F1, **Controls**, **Key bindings**, **Shortcuts**: one press opens a page of the menu at once, as the shortcuts under ZL do, without
opening those first. Click **+** beside a page, press a key, a mouse button or a spare button of the controller (in the older window, then **Apply & Save**).
There is one for every shortcut the game offers: Characters, Heroes, Map, Area Map, Affinity Chart, Quests, Show Quest Route, Items,
Party Skills, Party Formation, Hero Roster, Training Drills, Tips, Control Guide, System, Save, Change Time, Options, and Future
Redeemed's Affinity Goals, Unity, Collectopaedia, Enemypaedia and Community. None is bound at first. The game's own rules hold: a page
the story has not given yet, or one that cannot be opened in a fight, stays closed.

They work from inside the main menu and its pages too: the open page closes by itself and the other one opens, usually within a second. The
button that opened a page closes it again. A question on the screen is answered with No, as with B, so nothing is saved or changed by it.

These buttons of a controller can be bound, to a shortcut or to any other action of that list: paddles, the extra buttons some
controllers have (M buttons, share, capture), the touchpad's click, both stick clicks and View / -. A stick click or View / - that is
bound no longer does what it did before; View / - with Menu / + still opens the F1 menu. The controller has to send its extra buttons
as buttons of their own: many do so only in one of their modes, or after a firmware update, and otherwise repeat another button.

**Speed up Arts (hold)**, in the same list under Buttons, speeds up Chain Attack and Heroes' Vault Arts while the key or button is down, when
**Chain Attack and Vault animations** is on 2x or 4x. It works beside the speed-up button chosen there and does nothing else in the game.

In `controls.ini` they are lines of `[bindings.all]`, such as `F5 = open_map`, `PadPaddle1 = open_quests` or `F6 = speed_up`.

## amiibo from a file

A dump of the tag in one of your own figures can take the figure's place on the reader.

1. Put the file into `recompdata/amiibo` (the launcher's **amiibo** button opens it).
2. Choose it under **amiibo file**, in the launcher before you start or in the F1 menu while you play.
3. In the game open the main menu, **System**, **amiibo**. (Future Redeemed has no such entry.)

The file is read once each time you open that page, as if the figure were lifted off again. To scan several in a row, stay on
the page and choose the next one in the F1 menu: it is read as soon as the menu is closed. The game's own limits apply: three
figures a day, and each of them once (the first scan of a figure with a special reward does not count). A save from a console may
have to wait a day after its first scan here, as it would on another console.

The file is only read, never written. It needs the tag as read from the figure: 540 bytes, or 532 (without the last two pages) or
572 (with the signature behind them). A decrypted dump does not work, and no key is needed. A file that cannot be used counts as
an empty reader; the F1 menu and the log (`nfp`) say why. While a file is chosen, a Pro Controller is not asked for a figure. No
amiibo files come with the port, and it has no list of them.

## Cheats (F1 menu)

The F1 menu's **Cheats** page asks first: *Turn on cheats?* **Turn on** opens it and is remembered
(`[xc3] cheats = true`); **Not now** leaves everything as it is and the tab asks again on the next click. Switching
**Cheats** off in the tab stops them all and puts the game's own values back, and the tab asks again after that. The tab is in the menu
only, not in the launcher, so that a player always meets the question in the game first.

| option | file | key | default |
|---|---|---|---|
| EXP rate | `nxrt.ini` | `[xc3] reward_exp` | `1` (the game's own); 0x to 10x |
| Class EXP rate | `nxrt.ini` | `[xc3] reward_class_exp` | `1` |
| Class unlock speed | `nxrt.ini` | `[xc3] reward_class_unlock` | `1` (the game's own); 1x to 10x |
| Gold rate | `nxrt.ini` | `[xc3] reward_gold` | `1` |
| Meal duration | `nxrt.ini` | `[xc3] meal_duration` | `1` (the game's own); 1x to 10x |
| Damage taken | `nxrt.ini` | `[xc3] damage_taken` | `1` (100%); 50%, 25%, 10%, 0% |
| No fall damage | `nxrt.ini` | `[xc3] no_fall_damage` | `false` |
| Pick any hero | `nxrt.ini` | `[xc3] any_hero` | `off` (the game's own rule); `met`, `all` |
| No Arts cooldown | `nxrt.ini` | `[xc3] arts_ready` | `false` |
| Support Art radius | `nxrt.ini` | `[xc3] support_radius` | `1` to `5` (default 1x). With Cheats enabled, widens circular party heals, buffs and new fields. |
| Arts fill rate | `nxrt.ini` | `[xc3] arts_fill` | `1` (the game's own); 1x to 10x |
| Talent Arts always ready | `nxrt.ini` | `[xc3] talent_arts_ready` | `false` |
| Talent Arts fill rate | `nxrt.ini` | `[xc3] talent_arts_fill` | `1`; 1x to 10x |
| Chain Attack always ready | `nxrt.ini` | `[xc3] chain_gauge_full` | `false` |
| Chain Attack fill rate | `nxrt.ini` | `[xc3] chain_gauge_fill` | `1`; 1x to 10x |
| Movement speed | `nxrt.ini` | `[xc3] move_speed` | `1` (the game's own); 1x to 3x, outside fights |
| Items picked up | `nxrt.ini` | `[xc3] item_amount` | `1`; 1x to 10x |
| Pick-up range | `nxrt.ini` | `[xc3] pickup_reach` | `1` (1.8 m); 1x to 100x (180 m) |
| Lower levels early | `nxrt.ini` | `[xc3] early_level_down` | `false` |
| Vault hero HP | `nxrt.ini` | `[xc3] vault_hero_hp` | `1`; 1x, 2x, 5x or 10x |
| Vault protection target HP | `nxrt.ini` | `[xc3] vault_target_hp` | `1`; 1x, 2x, 5x or 10x |
| Vault Build Points | `nxrt.ini` | `[xc3] vault_build_points` | `1`; 1x, 2x, 5x or 10x |
| Affinity Points rate | `nxrt.ini` | `[xc3] affinity_points` | `1`; 1x to 10x |

The rates apply to enemies defeated in battle, from the next one on, while the game runs. They do nothing while
`cheats` is off. **Meal duration** is how long the bonus of a meal lasts; it applies from the next meal, and a meal already
eaten keeps the time it was given, also after the cheats are switched off. **Class unlock speed** is how fast the
icon of a class a character has not unlocked yet fills up while somebody with that class fights beside them. The Class EXP rate does not change it. What has filled stays in your save.
It multiplies what the game itself gives: a hero in the party counts twice as much as one of your own characters using that class, and several of them
add up. Only classes used in the fight fill. A character who is part of an Ouroboros form when an enemy falls gets their share when the fight is over.

You can also preset **Lower levels early** and the three **Vault** options in the launcher's Game settings.
They take effect only after you turn on Cheats in F1. Reopen Level Up at a rest spot to lower levels before
finishing the story. The game handles the exchange for Bonus EXP. Vault hero and protection target HP apply
from the next mission. Vault Build Points apply at results and leave the first-clear bonus and cap alone.
Turning cheats off leaves confirmed level changes and earned points in your save.

The battle cheats cover your whole party, heroes and Ouroboros forms included; enemies are not changed. **No fall damage** lets the party land from any height unhurt;
falling out of the map still puts you back at the last landmark. **Movement speed** makes the party walk and run faster on the field, on top of the
speed the characters have learned or wear; in a fight, on ladders, in vehicles and in scenes the game's own speed stays. **Pick any hero** changes who can be chosen on the main menu's Heroes page, in the main game only. *Heroes met*: everyone who has
turned up so far, also while the story has them away. *All heroes*: also those you have not met, at the level the game gives a new hero at that moment. The story
does not expect them, and once one has been in the party the save counts them as met, also with the cheat off again: keep a save from before. While the story lets nobody change the hero, one picked with the cheat can only be removed with the cheat on. Two people who only
travel along in a story chapter cannot be picked, since the game has no picture or class name for them. **Chain Attack always
ready** waits until the story has given you Chain Attacks. The three **fill rates** make a gauge fill faster instead of keeping it full. **Items picked up** counts for what you collect on the field (collectables,
what enemies and chests drop, Nopon Coins) and for the Ether from an Ether Channel, not for gold, key items, or what you buy, craft or get
from a quest; for gold there is the gold rate. Where the game waits for an exact number of an item, as the tutorial at the first container
does, one pick-up gives that number and no more. What you got with a cheat on stays in your save.

Below them the tab lists the cheats of mods you installed yourself (`recompdata/mods/<name>/cheats/<build
id>.txt`, Atmosphere format) with a switch each; a change applies at once. A cheat titled `Group = choice` is one choice
of a group, and only one choice of a group is on at a time.

**A mod's cheat goes first.** While a cheat of a mod is on that does the same as one of the options above (a pick-up distance, a damage or
reward rate, ...), that option is grey, names the mod and does nothing, because the two would add up or cancel each other. What you had
chosen there is kept and counts again once the mod's cheat is off. A cheat or patch that rewrites the game's code is recognised by the
place it changes, any other cheat by its title, so one with an unusual title is not noticed: leave the option above at the game's own value then.

The cheat lists are Atmosphere's: every code type of its cheat virtual machine (0 to 9, A, C0 to C4, FF0, FF1, FFF) and
the memory regions main, heap, alias and aslr, run once a frame. A section in braces (`{...}`, the master code) is on
whenever a cheat of its file is on. The folder can be `cheats/` directly in the mod or under
`atmosphere/contents/<title id>/` or `contents/<title id>/`; the file's name is the build id of the game's `main`, so a
list written for another version of the game is not loaded.

A cheat that only rewrites the game's code (writes into `main`'s code, optionally with new code placed after the end of
the program) cannot run that way in a recompiled game. The tab marks it; switching it applies **the next time the game
starts**, when the setup builds it into the game like a mod's code patch (see [What a mod folder can
hold](#what-a-mod-folder-can-hold)). Pause and break codes (FF0, FF1) do nothing here.

## Optional Iris combat meter

Starting with v0.1.51 the game includes the combat v1 host. Iris is a separate native Windows plug-in and is off by default. Download `Iris.zip` from the [Aionios-Iris releases page](https://github.com/Puddz/Aionios-Iris/releases); its source is in the same repository. Only install a ZIP from a source you trust. The version check establishes compatibility, not authorship. Since v0.1.201 a Chain Attack that finishes the enemy is recorded too. Iris 0.1.1-dev and later count every hit in full, overkill included, as the game's own Chain Attack total does.

- In Aionios Native, open Mods and choose **Install or update Iris**. Pick the standalone ZIP, then enable **Iris.zip** after building the game.
- In RecompLauncher, choose the optional Iris ZIP in Easy Setup and run preparation. Enable **Iris combat analytics** under Display. To update manually, use **Open Mods Folder** and replace **Iris.zip** without extracting it. Clear the old Easy Setup selection first so future setup runs do not reinstall it.
- In game, open **F1 > Iris** for the plug-in, meter, history and appearance settings. Restart after enabling the plug-in. F2 opens history and settings. F3 toggles the meter. These controls use the same setting as F1 and both launchers.
- To remove Iris, disable it, close the game, clear any Easy Setup selection and delete only `recompdata/mods/Iris.zip`. Keep `recompdata/mods/Iris/` for local history. Existing development users can install their standalone ZIP using these steps. Back up saves and history before changing installations.

The combat v1 package contains exactly `mods/Iris/{manifest.json,Iris.dll,README.md,assets/iris.svg}`. Its manifest declares schema 1, ID Iris, platform windows-x64, library Iris.dll, entry IrisOpenV1 and version 1 for combat, canvas and input. The limit is 16 MiB compressed and uncompressed. The host checks the supported game build separately from the port version. Keep v1 entry points, sizes and layouts stable across port releases. Incompatible interfaces need a new version. File replacement mods keep their existing loader and switches.
