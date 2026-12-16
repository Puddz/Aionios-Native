# shader-cache

The tools that build the shader cache from **your own** game files: `bf3.ard` and the four DLC archives
(`dlc01..04/bf3_dlc0N.ard`) in add-on `010074F013263009`.

The cache cannot be shipped. Every entry in it is SPIR-V translated from the game's own shaders, so it is a
derivative work; this repository carries the tools and nothing else. You run them against your own dump and
the result stays on your machine: `xc3/build/boot/shader_cache/spirv` from a checkout, `<data>/cache/shaders/spirv`
when the setup engine (`tools/setup/xc3_setup.py`, stage `shaders`) builds it for a release.

## The three steps

| step | tool | what it does |
|---|---|---|
| 1 | `ard_index.py` | scans an archive for the `xbc1` record magic and writes the record index |
| 2 | `extract_embedded.py` | decodes the shader blocks embedded inside those records (groups and `.wipac` archives) |
| 3 | `build_cache.py` | translates what the cache is missing with the shader harness and installs the `.spv` files and their `results.tsv` rows |

Per archive, each into its **own** folders (see [XC3](#xc3-bf3ard) for why):

```powershell
$d = 'xc3\game\dlc\010074F013263009\romfs'
$h = 'third_party\fefw-recomp\tools\shaders\build\publish\win-x64\spirv_harness.exe'
python tools/shader/cache/ard_index.py        --ard $d\bf3.ard --out work\shaders\bf3.tsv
python tools/shader/cache/extract_embedded.py --ard $d\bf3.ard --tsv work\shaders\bf3.tsv --out work\shaders\bf3
python tools/shader/cache/build_cache.py      --blocks work\shaders\bf3 `
    --cache xc3\build\boot\shader_cache\spirv --harness $h --jobs 10
# then dlc01\bf3_dlc01.ard ... dlc04\bf3_dlc04.ard, each with its own .tsv and --out folder
```

`build_cache.py --ard <archive> --work <folder>` runs all three steps in one command (one `--work` per archive).
It translates only what the cache is missing (the cache is append-only), can rebuild the preload pack if you pass
`--pack-tool` and `--pack`, `--dry-run` reports the plan, `--json` emits one object per step, and the exit codes are
0 ok / 2 bad arguments / 3 input mismatch / 4 missing dependency / 5 a step failed — so a GUI or a wrapper can drive
it without parsing prose.

## The record format

```
.ard record
  0x00  "xbc1"          magic
  0x08  u32             uncompressed size
  0x0c  u32             compressed size
  0x14  name            NUL-terminated, padded to 0x30
  0x30  payload         zlib (XC2) or zstd (XC3); xbc1_codec.py picks by the payload's magic
```

The records are **not contiguous**: their offsets are scattered with gaps, so the index cannot be produced by
walking. Scanning for the magic and validating each candidate by decompressing it is both simpler and safe: the
rare candidate that is a coincidence inside compressed data is dropped.

## XC3 (bf3.ard)

The same tools read *Xenoblade Chronicles 3 - Nintendo Switch 2 Edition*. Point them at each archive in add-on
`010074F013263009` (`bf3.ard`, `dlc01..04/bf3_dlc0N.ard`) and give every archive its **own** `--out` folder: each
run writes its own `manifest.tsv`, so two archives sharing a folder lose the first one's list. The differences:

| | XC2 | XC3 |
|---|---|---|
| record payload | zlib | zstd (record version 3); `xbc1_codec.py` picks by the payload's magic |
| control section | always 0xd8 | its own length at +0x30: 0xd8, 0xe0, 0xf8, 0x108 or 0x170 |
| layouts | groups (+ `ndsr.pck`) | HCPS selection tables, nested Firehawk streams, groups and NDSR program offsets |

On 3.0.0 the updated parser found 21,906 distinct hashes in the 92,893 records of `bf3.ard`.
The four DLC archives provided 371, 683, 586 and 10,364 respectively, with 28,775 unique hashes
across the five archives. HCPS selection tables locate code independently of the preceding program's
padding. Firehawk archives can contain compressed shader groups. NDSR stores code before its control
table, so treating control padding as forward code produced invalid entries.

The setup checks the extractor stamp alongside the harness stamp. Repeated preparation adds newly
discovered shaders while retaining earlier entries. Runtime-only blocks still need `NXRT_NVN_DUMP_MISSING`.
Translate that folder with `--blocks` after a run (the setup engine's `play` does it when the game closes).
In a private sample, 10 of 1,279 runtime discoveries were absent from both archive inventories. Two compute shaders (a luminance
histogram, `5f722ce1044057c7` and `be38679c314933f6`) were refused until 2026-12-11 for the instruction `0x59f`: it is
`SURED`, an atomic add into an image with no result. They translate and pass `spirv-val` now; no test run has shown the
game dispatching them, so their output has not been compared with anything.

## The embedded group format

```
control sections first, contiguous, 0xd8 apart
code areas follow at  code_base = round_up(last control + 0xd8, 0x1000)
each block at the previous one rounded up to 0x100
```

The 0xd8 stride is XC2's; in XC3 each control section gives its own length (see the table above).

A block is identified by the first 16 hex digits of the SHA-1 of its code — the same hash the runtime looks a
shader up by. Pass `--known` with a `manifest.tsv` from a `-dump` run and the summary reports how many of the
extracted blocks the game is actually known to ask for; without it the extraction still works, you just lose
that check.

## The results header

The header must come from the harness, never from a hardcoded string: the runtime locates the resource records
by looking for a column literally named `resources` (`parse_results_tsv` in `nvn_shaders.cpp`), so a cache
written under any other header silently loses every shader's descriptor bindings and the scene renders flat.

## The program list and the preparation

`extract_embedded.py --programs <file>` also writes which vertex and fragment (and geometry) blocks belong together,
for every group and NDSR container (`MPRPRG01`: a count, then three 64-bit code hashes per program). The setup keeps one
list per archive in `cache/shaders/programs/` and merges them into `cache/shaders/programs.bin`; its last stage runs
`xc3_boot.exe --prepare-shaders`, which has the graphics driver compile both halves of every listed program and keeps
the result in `pipeline_cache.bin`. `prepare.state` beside the list names the GPU and driver; after a driver update the
game repeats the step at its next start, with the progress in the window title.

Measured 2026-12-11 on 3.0.0 (RTX 4090, 32 threads): 18,104 programs from the five archives, covering 21,976 of the
22,997 archive blocks. A traced field frame drew with 98 vertex/fragment pairs, 95 of them in the list. With every
shader made new to the driver (`[nvn] spirv_salt`), the preparation took 42 s and wrote a 285 MB cache. A first run
into the field then spent 2.3 s of worker time on its 2,607 shader parts instead of 24.2 s. The count of draws that
waited a frame for their pipeline did not fall (about 850 to 1,200 in the first 30 s either way): a new pipeline is
always looked up off the render thread first. The four frames over 100 ms of that route are the same with and
without it, so they are not shader work. Not measured: a slower PC, and anything on screen (the runs were headless).

Not in the list: programs stored as single `[control][code]` records (about 1,000 of the 2,418 archive blocks that
route used), and the blocks the game builds at run time. Those are compiled in the background as before.

## Still missing

Nothing in this folder. The preload pack is now `pack.py`; pass `--pack <path>` and the chain rebuilds it.

## Platform

The three tools here are plain Python with no Windows calls, and the shader harness is .NET 10 with explicit
`OperatingSystem.IsWindows()` branches, so the whole shader pipeline runs on Linux and macOS as well. Only the
*runtime* build is Windows-bound today (clang-cl and the MSVC headers).

## Comparing shader inventories

Extract both versions from the same five archives using the same record indexes. Keep each
version in its own folder, with one subfolder per archive named bf3, bf3_dlc01 through
bf3_dlc04. Each subfolder must contain the extractor's manifest.tsv. The comparison also
accepts those manifests named bf3.tsv and bf3_dlcNN.tsv directly under each folder.

    python tools/shader/cache/compare_inventory.py work/ours work/reference --cache xc3/build/boot/shader_cache/spirv --runtime work/missing-xc3/manifest.tsv --details work/private-differences.json

The two optional inputs describe a local cache and a runtime dump. The cache's adjacent
stage/*/out/results.tsv files can identify translation failures and successful retries.
A missing file or an archive hash alone does not establish that translation failed.
The tool deduplicates across archives by the same code SHA-1 prefix used by the runtime.
The optional private details file must be a new path. Keep it and the manifests out of Git.
