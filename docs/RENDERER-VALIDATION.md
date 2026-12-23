# XC3 renderer and prompt validation

Local Windows testing used Aionios v0.1.51 and the [oakosb reference revision](https://github.com/oakosb/xc3-ns2-recomp/tree/52c1a0319bf467794843bf21ca1309187e72d917). All tests used private data directories. No game files or captures belong in this tree.

## Reproducing the checks

Build the release runtime with the toolchain in [BUILD.md](BUILD.md). Use a prepared test install, a disposable copy of its saves, controls, pipeline cache and translated shaders, and one game process at a time. Keep a clean copy of the initial test directory for each run. Run the boot executable from that directory with the usual setup environment from `python tools/setup/xc3_setup.py emit-env`, `NXRT_INI` pointing to its own nxrt.ini and the following arguments.

    bin/xc3_boot.exe --exefs cache/game/exefs --link host --gfx headless --log play.log

Use the runtime DLL from the build under test beside the boot executable. The tests used native render quality, 1920x1080 game resolution, TAAU, frame generation off, a paced muted audio sink and an RTX 5070 Ti. Set `NXRT_GFX_VALIDATION=1` for correctness checks. Keep shots and generated hashes private. For A/B comparisons change only the feature flag and use the same starting files.

- For the title sequence, use `NXRT_PLAY_SELFTEST=wait:1350,pass` and `NXRT_NVN_SHOT_FRAMES=600,900,1050,1200`. Set `NXRT_GFX_WINDOW_WIDTH`, `NXRT_GFX_WINDOW_HEIGHT` and `NXRT_XC3_ASPECT` for each output. Do not request a screenshot on the exit frame, as the self-test can exit before the PNG finishes writing.
- For prompts, set `[prompts] style = xbox` in controls.ini. Use `NXRT_PLAY_SELFTEST=wait:2100,set:prompt_style=playstation,wait:180,expect_ini:style = playstation,set:prompt_style=switch,wait:180,set:prompt_style=auto,wait:120,set:prompt_style=xbox,wait:120,expect_ini:style = xbox,pass`. Check the lines with `xc3.prompts` in the log and the saved controls. Button layout controls bindings independently of the prompt style.
- For combat, set `NXRT_XC3_VAULT=1`, `XC3_VAULT_TEST_STAGE=1`, `NXRT_XC3_IRIS=0`, `NXRT_NVN_FEEDBACK_STATS=1` and `XC2_PRESS=A@20,A@23,A@26,A@29,A@32,A@35,A@38,A@41,A@44,A@47,A@50,A@53,A@56,A@59`. Toggle `NXRT_NVN_DYNAMIC_RENDERING_LOCAL_READ` between 0 and 1. Use `NXRT_PLAY_SELFTEST=wait:3000,pass` for validation or `wait:2400,pass` without validation and screenshots for timings.
- Run `python -m unittest discover -s tools/tests`, `python tools/ci/check_invariants.py`, `python tools/ci/check_links.py`, `python tools/ci/config_table.py --check` and `python tools/build/gen_launcher_manifest.py --check`. The [inventory tool](../tools/shader/cache/README.md#comparing-shader-inventories) takes the two sets of manifests and optional cache and runtime inputs.

## Results and limitations

Both the original and modified builds captured frame 3,300 on the repeated 80-second baseline route with `XC2_PRESS=A@40,A@45`. Both logged Vulkan warnings about unused fragment outputs and mismatched fragment output types. Neither logged a validation error. Combat timing varies, so numbered screenshots alone cannot prove visual equivalence.

The display tests passed at 1280x800, 1920x1200, 1280x720, 2560x1080 and 2560x720. Both tall runs reported camera aspect 1.6. The original 1280x800 movie frame filled the output. After the fix, the decoded 3840x2160 prologue occupied 1280x720 or 1920x1080 with 40 or 60 black rows at each edge. This held at frames 4500, 4800 and 5000. The menu at 3300 still filled both outputs. To reproduce, start with Continue highlighted, disable Vault and Iris, use `XC2_PRESS=A@40,A@45,DPU@52,A@55,A@59,A@63,A@68,A@72`, and capture those frames before exiting at 5100. Input times are seconds. The touch test checks corners, centre and padding for each client size. Physical window resizing and clicking remain unverified. The prompt script updated both atlases, restored Switch and saved both requested styles. Physical pad hotplug and automatic detection with multiple real controllers remain unverified.

### Shader coverage

Both parsers read the same decompressed records in the five 3.0.0 archives of add-on 010074F013263009. Counts use the first 16 hex digits of the SHA-1 of shader code. An extracted hash does not establish a successful translation.

| Archive | Original Aionios | Reference | Shared |
| --- | ---: | ---: | ---: |
| Base | 17,312 | 21,928 | 17,288 |
| DLC 1 | 371 | 371 | 371 |
| DLC 2 | 465 | 683 | 465 |
| DLC 3 | 497 | 586 | 497 |
| DLC 4 | 8,035 | 10,364 | 8,035 |
| Unique across all archives | 22,997 | 28,797 | 22,973 |

All 24 Aionios-only hashes were rejected by the translator. The reference explicitly follows HCPS/SLCT offsets and nested compressed Firehawk records. Of 5,824 reference-only hashes, 1,267 also occurred in the local runtime dump. The local cache had 24,250 installed entries. It contained all 1,279 runtime discoveries, including 10 absent from both archive inventories. Two historical failures now have successful translations. The remaining 4,557 reference-only hashes were absent from the local cache.

After adopting the selection tables and nested archive decoding, the reader recovered all 45 missing shaders from The Colony Sigma Battle and all 38 from Scars of War. The updated archive counts are 21,906 / 371 / 683 / 586 / 10,364. All 28,775 distinct hashes overlap with the reference. The only remaining 22 reference-only entries came from reading NDSR control padding as code and were rejected by the harness. Aionios had previously made the same mistake with 24 different entries. The corrected parser uses only the NDSR instruction table for this record. The original 22,973 supported hashes are still present. Of the 5,802 newly identified valid blocks, 1,267 were already in the runtime cache. The additional 4,535 validated and installed into the isolated cache, giving 28,785 entries including the ten runtime-only blocks.

The existing AST optimizer already guards atomics and calls and the SPIR-V backend handles nested else-if blocks. An earlier dead-code pass could still discard the operand chain feeding an atomic or call. The original translator failed all five side-effect cases in the optimizer test. The patched one passed those and the pure copy control. The AST probe also retained the conditional atomic and final discard after folding a nested else-if. After rebuilding, the harness validated 22,973 archive translations and 1,279 runtime translations. Every successful output matched its installed module byte for byte, so this test required no replacement or removal of cache entries. The same 24 unsupported records failed. The runtime sample contained 1,044 modules with branches and kills and two with atomic adds. These counts do not prove which branches ran. The runtime now maps GLSL floating min, max and clamp to their numeric variants when loading cached modules. The synthetic test in `tools/tests/test_spirv_nan.cpp` checks opcode selection, other imports, malformed instructions and idempotence. Five local examples passed `spirv-val --target-env vulkan1.3` after rewriting and contained the expected numeric operations, discard, atomic add or compare-exchange. The predicated switch guard matched 69 vertex modules out of 24,250 cached modules after output initialization. All 69 passed the same validator. The GPU probe additionally checks NaN on either side of min/max, NaN saturation and positive infinity saturation using generated input. These yielded the expected numeric values on this card.

### Dynamic rendering local reads

The title route had zero eligible barriers. In 3,000-frame validation runs of Vault mission 1, the enabled path kept 27,487 barriers inside rendering and broke the pass 15,290 times. The disabled path broke the pass 42,629 times. The runs did not reach precisely the same game state. Both reported zero feedback clone bytes. This counter measures explicit image copies only.

In four capped 2,400-frame runs without validation (off, on, on, off), the time per frame from frames 1,200 to 2,400 was 16.667, 16.667, 16.666 and 16.667 ms. The two enabled runs reported 12,798 and 11,955 feedback pass breaks. The two disabled runs reported 33,164 and 32,040. The 60 FPS cap prevents a throughput conclusion. Local reads remain off by default. These measurements precede the dedicated generated-primitive query and switch guard changes.

## Integrated check and open questions

The subsequent build with independent generated-primitive queries and the particle switch guard ran Vault stage 1 for 2,700 frames at 1280x800 with local reads and validation enabled. Both query types were created. The run logged 19,973 in-pass feedback barriers, reached the tutorial and passed the self-test without a validation error. Both the clean baseline and candidate reported 296 unsuccessful pipeline prewarm attempts out of 6,156 queued. The game continued to render. Those attempts are distinct from shader translation failures.

The first two-point geometry test failed because the second emitted point lost components. The stream-out pipeline now preserves the geometry stage, patches its topology and retains unwritten components between emits. Combat exercised two geometry variants with 172-byte stride. Enabling the geometry stage exposed Vulkan rule 08776 twice. Using maintenance5 or disabling programmable geometry point size where unavailable resolved those errors on the tested device. A repeat with control-buffer write-back passed 2,700 frames with 20,254 in-pass barriers, 14,018 pass breaks and no validation errors. The switch guard did not match in this Vault scene. It matched five modules in The Colony Sigma Battle and seven in Scars of War before cache expansion.

### Event Theater comparisons

Start with Continue highlighted, disable Vault and Iris, and use the same expanded 28,785-entry private cache for all three builds or configurations. Set feedback statistics and validation as for combat above. For Scars of War, use 1280x720, 16:9 and the following settings.

    XC2_PRESS=A@40,A@45,DPD@50,DPD@51,A@53,A@58,DPR@60,DPR@61,A@65
    NXRT_PLAY_SELFTEST=wait:5100,pass
    NXRT_NVN_SHOT_FRAMES=3150,3300,3450,3510:4980:10,4170:4180:1,4380:4390:1,4620:4630:1

Point `NXRT_NVN_SHOT_DIR` at a fresh absolute directory. The clean v0.1.51 build does not process this self-test exit, so end only the disposable test instance after the last capture. All three runs captured 178 frames without a validation error or a missing translation. The two candidate runs passed the self-test and each logged eight particle guard matches. With local reads disabled there were 34,816 feedback pass breaks. With them enabled there were 23,398 local barriers and 11,436 breaks. Both reported zero clone bytes. There is no demonstrated copy-volume saving on this hardware.

To match shots, sample RGB every 12 pixels on each axis and choose the smallest mean absolute difference within 200 frames of the source frame. Then measure all RGB pixels at full resolution. The off/on pairs 4380/4400, 4450/4470 and 4540/4550 differed by 4.20, 2.09 and 0.58 levels out of 255 respectively. The clean/enabled pair 4450/4560 differed by 0.39. Fast movement makes this unreliable for individual particles. For example, off/on 4720/4730 differed by 22.08 levels. Blue highlights also appear on solid objects. These captures cannot establish identical effects or a fix for every missing particle.

For The Colony Sigma Battle, remove `DPR@61` from the Scars of War input sequence. Set 1280x800, 16:10, Xbox prompts, validation and local reads on, then use these overrides.

    NXRT_PLAY_SELFTEST=wait:5400,pass
    NXRT_NVN_SHOT_FRAMES=3150,3300,3450,3600:5100:30,4110:4115:1,4500:4505:1

The final rebuilt DLL passed with 64 captures, seven guard matches, 58,177 local barriers, 9,658 breaks, zero clone bytes, no missing translations and no Vulkan validation errors. The two consecutive sequences had no duplicate or blank frames. Fire and smoke remained visible through frames 4110–4115. These captures do not isolate which render target produced the smoke. This last run includes the additional pending-report checks on feedback control operations and the simplified atlas lookup made after the three Scars of War runs.

### Standalone regression tests

From the repository root on Windows with the runtime dependencies staged, LLVM, the Vulkan SDK and .NET 10 installed, run the following in PowerShell.

    python tools/tests/run_renderer_checks.py --gpu
    dotnet build third_party/fefw-recomp/tools/shaders/harness/SpirvHarness.csproj -c Release
    pwsh -NoProfile -File tools/tests/test_shader_optimizer.ps1

The optional GPU tests need the validation layer and a first Vulkan device with graphics, Vulkan 1.3, geometry shaders, transform feedback stream queries, generated queries under discard and pipeline statistics. The runner compiles its own fixtures in a temporary directory. The optimizer test uses the Release assembly. To repeat the translation comparison, use the built `spirv_harness.exe` under `third_party/fefw-recomp/tools/shaders/build/bin/Release/net10.0` with `--batch <blocks> --out <new-directory> --jobs 3 --target-env vulkan1.3` on each extracted archive and the runtime missing directory. Compare outputs by filename and byte content against a private copy of the loose cache. Never discard an existing cache or its runtime-only entries.

- The record scanner exercises direct and indirect draws, reset/report boundaries, sibling calls, a reset inside a child followed by a report in its parent, and a geometry draw in a later submitted list.
- The GPU draws one direct point before starting stream capture and two indirect points during capture. Geometry emits two points per input. The wider window reports six generated. The stream needs four, writes three into 36 bytes and four into 48 bytes. Both query paths passed with two alternating ranges over four submissions. The last two submissions save and restore the byte counter across a rendering break. A CPU edit in the other range survived until reuse.
- The mirror test models eight submissions with overlapping exclusions, partial CPU edits and a four-byte counter on one page. It exercises the runtime range subtraction function. It cannot prove the timing of concurrent guest and GPU writes. On devices without generated queries, mixed geometry and ordinary draws in differently timed windows may still share a stream query.
- The volume probe clears four base slices and two slices at mip 1, then replaces the second slice at that mip on two consecutive submissions. All 72 texels matched on each read-back. The existing volume layout barrier already covers all slices. A volume array view can serve as an attachment but cannot be used as a descriptor.
- Synthetic pad changes check Auto, three forced styles, both label layouts, two atlas sizes, replacement textures and exact restoration of the original blocks. The tests use generated data only.
