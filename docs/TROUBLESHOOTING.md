# Troubleshooting

Symptom first. Each section says what to look at, and what it usually means.

If the build from source failed, go to [QUICKSTART.md](QUICKSTART.md#common-failures) instead.

The project is early: the game boots, plays the title movie, shows the Extra Content screen, runs the opening
cutscene and reaches the playable field and first battle at 60 fps in scripted Linux headless runs. A complete
playthrough has not been verified, so problems later in the game are expected and worth reporting.

## Read the log before anything else

Every launch writes one file: `recompdata\logs\` in a release, `work\logs-xc3\play-<time>.log` from
`tools\run\play.ps1`. The first twenty lines are the ones that matter.

```
runtime: nxrt starting (ABI ...)
gfx: features: geometry 1 float64 1 ... hostMemImport 1 pushDesc 1 uboRobustness 0
gfx: swapchain 2560x1440, 4 images, format 64, color space 1000104008 (hdr10), present mode fifo
nvn: gpu: ... pools imported, shader cache ...
```

- `gfx: features:` is what the driver says it can do. A `0` where you expect a `1` is a real clue: `hostMemImport`
  missing means the runtime cannot import the guest's memory, and nothing will work.
- `gfx: swapchain` tells you the actual resolution, colour space and present mode. If the window is not what you
  asked for, it is here.
- `runtime: host symbols:` names every linker map that was read, including `xc3_rt.map` beside the DLL - the
  runtime's frames are in the DLL. The `self-check` line under it resolves a function of the DLL through that map: a
  name in brackets means the map belongs to this build, `xc3_rt.dll+0x...` with nothing after it means there is no
  usable map, and a map from an older link is refused rather than trusted.
- `runtime: guest names:` is how many of the game's own functions a dump can name; `none` means `<exe>.names` is
  missing beside the exe.
- If the log stops before `swapchain`, the failure is in device creation, not in the game.

Two switches turn the log into a real diagnostic:

```ini
[gfx] validation = 1     ; the Vulkan validation layer's VUIDs - always the first thing to try
[gfx] log_fps = 1        ; one line per second: frame times, plus the GPU time of the present pass
```

## The game closes by itself

Read the last lines of its play log, and `xc3_boot_crash.txt` beside the program if there is one.

- **`HOST EXCEPTION ...`**: the game's own report. `PROGRAM ABORT`, `UNCAUGHT C++ EXCEPTION`, `PURE VIRTUAL CALL` and
  `INVALID ARGUMENT TO A C LIBRARY FUNCTION` are ends a program gives itself; the lines under it name the exception, its
  text and the call stack (the function that threw it stands below `_CxxThrowException`).
- **`launcher: Windows names the file that failed: ...`**: no code of the game was asked, which is what a graphics driver
  does when it ends the process (exit code `0xc0000409`). The line comes from Windows' own event log and has the file, its
  version and the place in it; `the reason it gave` is the number the file left, 7 being its own `abort()`. It names
  where the program stopped, not always who caused it: a heap our code damaged shows as `ntdll.dll`, and a driver can stop over
  a wrong call of ours or a lack of memory.
- **`memory:`** lines come every 10 s and at every change of 1 GB. A system with next to nothing free, with the page
  file counted, makes any program or driver fail. `memory sample` lines have the same for the graphics card.
- **`MEMORY LIMIT EXCEEDED`**, exit code 3: the game stopped itself at its own memory limit.

## Nothing renders: the window is black

Work through these in order; each one eliminates a layer.

**1. Is the GPU doing anything at all?**

With `[gfx] log_fps = 1`, look at the present pass time in the per-second line.

- **Non-zero** (0.02 ms and up): the GPU is executing and the picture is wrong. Go to step 3.
- **Zero, or the line never appears**: the GPU is not executing. Go to step 2.

**2. Was the device lost early?**

Search the log for `device lost`, `VK_ERROR_DEVICE_LOST`, `vkQueueSubmit2` and `vkWaitForFences`. A device that
died at startup makes every later command a no-op: the game keeps running at full speed, audio works, the draw
counts look normal, and every pixel stays black. That combination is the signature.

The lines after it say what is known. `how far the card got` names the last piece of work the card began and the last
one it finished (a render pass, a compute job, a copy, the upscaler, the present), and for a pass its shaders; the
oldest one it did not finish is where to start looking (the barriers after a pass count as part of it). An NVIDIA card has the driver's own checkpoints for it, others are marked by
`[gfx] progress_markers`.

If you find it, or if you are on a GPU nobody has tested, try these in order:

```ini
[nvn] gpl = 0            ; VK_EXT_graphics_pipeline_library - the newest, least tested path
[nvn] async_submit = 0   ; one submission in flight instead of several
[gfx] present_mode = fifo
```

Then run with `[gfx] validation = 1` and send the first twenty VUIDs. Without them the next step is guesswork.

**3. The GPU runs, but the image is empty**

Check whether the failure is in the final composite rather than in the scene: if the **video cutscenes** are black
too, it cannot be the 3D pipeline — the two share nothing except the last blit. That points at the composite or at
a device that died silently.

Also useful: `[nvn] fb_debug = 1` explains why a sampler binding is or is not treated as a self-sampled
attachment, and the log warns when a binding gets a **dummy view** because the sampled format does not match what
the shader declares.

## The driver crashes, or the window closes

The event log will show `nvlddmkm` or `amdgpu` errors. A TDR is not a timeout here — raising `TdrDelay` does
not help, because the driver really did fault.

A report's host frames read `xc3_rt.dll+0x1a2b (nxrt::gfx::Device::create+0x3c)` when `xc3_rt.map` sits beside the
DLL, and only offsets without it: nearly every frame of a freeze is inside that DLL. The build writes the map next to
the DLL and a release ships it for this reason.

- `[nvn] gpl = 0` first. Pipeline libraries are the newest Vulkan feature this runtime uses.
- `[nvn] async_submit = 0` second.

A host exception `0xC0000094` (integer divide by zero) inside `amdvlk64.dll` while it builds a graphics pipeline was issue #80: XC3 has a vertex attribute with a 3-component 16-bit format (`RGB16F`) that AMD hardware cannot fetch as a vertex buffer format, and the driver crashed instead of returning `VK_ERROR_FORMAT_NOT_SUPPORTED`. The runtime now queries `VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT`, fetches such an attribute as two exact-width parts (2 + 1 components) so a tightly packed vertex never reads past its end, and combines them in the vertex shader with the missing fourth component set to 1. Both replacement formats must also be fetchable; if no supported plan exists the pipeline is refused before driver creation with an error naming the format. The log names the last pipeline it started, in the log and in the crash report. Older builds still crash on this input. On a driver without `VK_EXT_graphics_pipeline_library`, `shader prepare: skipped (...)` is expected: the game still compiles pipelines as it runs and keeps them in the pipeline cache.

## The frame rate is wrong

**Animations run fast above 60 fps (the objective marker pulses twice as fast at 120).** Fixed in v0.1.17. The game keeps its own frame rate, 30 or 60, in one variable (`main+0x1b089a0`), and screen layouts and other per-frame animation step by 30 divided by it each frame; the world itself moves by the clock. With the 60 fps lock lifted that variable stayed at 60, so the objective marker's pulse took 0.48 s at 120 fps where it takes 0.97 s at 60, and the title screen's glow 0.5 s for 1.0 s. The variable now follows the frame rate actually reached (never under 60, measured over a fifth of a second), which gives 0.94 to 0.97 s for both at limits of 120 and 144, also when the game runs under its limit. `[xc3] rate_sync = false` in `nxrt.ini` puts the old behaviour back. Measured by saving every frame of two seconds headless (`NXRT_NVN_SHOT_FRAMES=6000:6239:1`) and timing when the marker's picture repeats. Not checked: battle effects, cutscenes and menus.

**Well under 60 everywhere.** `[gfx] log_fps = 1` shows the frame time; `[nvn] replay_stats = 60` shows whether the
cost is on the CPU side (replay) or the GPU side.

**The picture gets softer for a while (render quality Native).** XC3 draws its scene at 88 or 75 % of the size when the graphics card
needs more than about 15 ms for a frame, as on the console, and goes back once the card has time again; the log says
`mip bias` with the new size. Up to v0.1.95 it also did that with a fast card, above 60 fps or on a slow processor, because
the port let it read half-written measurements; every change of size cost a frame of about 35 ms with DLSS. If the card is
the limit above 60 fps, the scene now keeps the size you chose, so the frame rate can be lower than before: a lower render
quality gives it back.

**Black or missing objects for the first minute, then slow frames, then normal.** The graphics driver had lost the shaders
prepared for it, or an update changed them. Since v0.1.105 the setup and each start in a window notice both and prepare them
again; the log line `shader preparation:` says why. `Aionios.exe --prepare` does the same check by hand. NVIDIA's driver keeps the
shaders of all programs in one folder and, once that holds more than 1 GB, throws out whole programs when the next one starts, so
another game could cost this one all of its shaders. Since v0.1.108 this game's are in a folder of their own,
`recompdata\cache\driver` (0.3 to 2 GB). It can be deleted: the game then prepares them again.

**Freezes of up to a second when a place or menu shows for the first time.** The driver builds many shader combinations at once. Since
v0.1.106 a release brings a list of the combinations the project has met, and the game builds them in the background from the start (the setup
log says how many `known combinations` were added). Anything not on the list still freezes once; the game then remembers it for
the next start in `pipeline_keys.bin`. Since v0.1.108 each is built once per graphics driver, in the first minutes of play, and only those
the game has loaded stay in memory; what is done is listed in `pipeline_keys.built`.

**Stutters, not a low average.** The first minutes in a new area can stutter while the game meets shaders it builds
at run time. They are dumped and translated in the background while it runs (`xc3_setup.py play` sets
`[nvn] translate_cmd`; the log says `translation in play` and `program linked in play`), and once more when it exits;
from a checkout, run `build_cache.py --blocks` on `work\missing-xc3`. The next session is smooth. Look for `hitch:` lines
for anything else.

**The render thread is the limit (`replay` in the `hitch: per frame` line is most of the frame).** Replaying the game's
draws is bound by memory speed more than by clock speed: on a Core Ultra 9 285HX the same field frame took 8.6 to
9.1 ms of render-thread time against 4.8 ms on a Ryzen 7 7800X3D, with the clock at 5.2 GHz. Moved to the slower
efficiency cores it lost only 18 %, where a plain compute loop lost 74 %, and a read of memory outside the 36 MB cache
took 140 ns on that machine. Five things help, each measured there with `tools/tests/render_bench.py`:

| setting in `nxrt.ini` | when | gain |
|---|---|---|
| `[gfx] upload_memory = system` | the graphics card is in an external enclosure or on a x4 link (GPU-Z shows the link; `auto` puts upload buffers in video memory, and every write then crosses that link) | 0.7 ms |
| `[sched] render_place = apart` | a processor with performance and efficiency cores | 0.2 ms |
| `[nvn] push_uniforms = true` | a processor with less cache than the frame needs (no gain on a Ryzen 7 7800X3D; the pipelines are built once more after the change) | 0.3 ms |
| version 0.1.12 or later | always | 1.5 ms |
| version 0.1.13 or later | always | 0.3 ms |
| `[gfx] cmd_thread = true` (on by itself since version 0.1.114, with six or more processor threads) | the render thread is still the limit and a processor core is free: a second thread makes the driver calls | 1.9 ms |

With all of them that machine reads 3.8 ms. If the picture or the stability changed with version 0.1.114, set
`cmd_thread = false` first and report whether that helped.

On a card in a normal x16 slot leave `upload_memory` alone. To see where the time goes on another machine, set
`[prof] sample_hz = 1000`, `sample_threads = nvn-render` and `sample_offsets = *`, and read the folded stacks the run
writes (`[prof] sample_out`).

**The graphics card is the limit, and it is in an external enclosure or on a x4 link.** The render thread is short
(`replay` well under the frame time) and the frame rate is still low. Run `nvidia-smi dmon -s puct` while the game stands
in the field: a card that shows 85 % or more in the `sm` column while it draws a third of its rated power, with over
1000 MB/s in `rxpci`, is waiting for the link and not drawing. XC3 skins its characters on the graphics card: one pass of
vertex shaders writes the skinned vertices into a 100 MiB buffer and the depth, shadow and G-buffer passes read them
back, about 345 bindings a frame. That buffer is the game's memory, so by default the card writes and reads it in system
memory, over the link. With

```ini
[nvn]
mirror_capture = true
```

every access of the card to the game's memory pools goes through a copy in video memory. Since version 0.1.34 this is
the default (`auto`: on when a quarter of the card's video memory is 1536 MiB or more, so from about 6 GB; the log says
`mirror_capture: on`), and the launcher and the F1 menu offer it as "Frame pipelining (mirror capture)". On a smaller
card `true` forces it, and it may then run out of video memory.
Measured on an RTX 5070 Ti at PCIe 3.0 x4 (Thunderbolt enclosure), Core Ultra 9 285HX, 2560x1440 DLSS Balanced, the field
frame of `tools/tests/render_bench.py`:

| | GPU time a frame | frame rate (headless) | card | link, to the card / from it |
|---|---|---|---|---|
| default | 10.0 ms | 88 to 101 fps | 105 W, 90 % | 1400 / 550 MB/s |
| `mirror_capture = true` | 4.8 ms | 123 to 132 fps | 115 W, 64 % | 630 / 160 MB/s |

In a window with frame generation the same spot went from 79 to 107 game fps to 138. The shadow pass went from 1.4 to
0.06 ms and the two G-buffer passes from 2.9 to 0.5 ms; `[prof] gpu_passes = true` prints that table. It costs about
700 MiB more video memory (1260 MiB of pool copies against 550) and 0.3 ms of render-thread time. In Colony 9 at
2560x1440 native on the same card the GPU time went from 14 to 4.5 ms a frame and the headless frame rate from 55-58 to
62-66 fps, where the render thread is then the limit. It has not been measured on a card in a x16 slot, nor on an AMD
or Intel card; `mirror_capture = off` is the old behaviour. `xc3_boot.cpp` sets three more keys with it
(`mirror_max_bind_mb = 256`, `pool_import_granule_mb = 128`, `mirror_gfx_storage_writeback = 0`): without the first two
the 100 MiB bindings still read system memory, and with the write-back on the frame rate fell to 25 fps.

## Graphics look wrong
- **The whole screen is one flat colour, or an object is missing**: usually a shader that did not translate. Search
  the log for `no translated shader`. Closing the game translates what the run asked for and the cache lacked
  ([tools/shader/cache/README.md](../tools/shader/cache/README.md)); the setup log says if one was refused.
- **Missing or wrong textures**: the ASTC-to-BC7 transcode runs at load time; a broken transcode shows as flat or
  black textures. From a checkout, check that `fetch_third_party.ps1` ran ([BUILD.md](BUILD.md), section 2).

## No audio

The runtime decodes Opus in software and hands it to the host's audio device. If there is silence, check the log for
`audio:` lines naming the output device.

## Continue loads an older save

**Continue** loads the save with the newest date inside. Versions up to 0.1.109 dated saves wrongly: ahead by as long as the PC had
been on, less an hour. After a restart of the PC a new save could therefore look older than one from days before, and Continue went back
to that one; **Load Game** still lists them all. Later versions write the right date and, for a save that is dated later than its file was
written, show the game the file's own time (`save date:` in the log). The files are not changed for it.

## The build (prepare) stops

`xc3_setup.py prepare` (what `Aionios.exe --prepare` runs) prints the reason last, before a non-zero exit, and a
`wrong-input game <reason>` line when the `.nup` cannot be used: it must be version 3.0.0 (`main` build id
`d93b70bcb9347c11c815f29b6f18bda0c4acbef1`) and carry the data add-on `010074F013263009`. A stopped build continues
where it left off on the next run. After the first build the `.nup` is not needed again; "the .nup is needed again" means that
files are missing in `recompdata\cache\game`, and the setup unpacks just those once you choose it. See [tools/setup/README.md](../tools/setup/README.md) for the stages.

## The game will not start

| what you see | what it means |
|---|---|
| `MapViewOfFileEx error 487` | the previous instance has not released its memory yet. Wait about 25 s after it exits |
| it starts and exits immediately | read the log: a missing ExeFS or add-on path is the usual cause |
| `permission denied` when linking | the game is running; it is single-instance |
| `VK_ERROR_INCOMPATIBLE_DRIVER`, `Vulkan 1.3 is required` | the GPU driver is older than Vulkan 1.3: install the newest driver for the card |
| `no Vulkan loader found` | `vulkan-1.dll` is not on the machine: no driver for the adapter in use (a VM or a remote desktop session does that too) |
| `no usable Vulkan 1.3 GPU` | Vulkan starts, but every GPU it lists falls short; the line names each one and what it is missing |

## When you report a problem

Open an issue with the log, your GPU and driver, and which build you ran. If you can, say whether it also happens
with `[dlss] upscaler = taau` and with a 1280x720 window — that separates renderer problems from upscaler problems.
