# tools/setup — the setup engine

`xc3_setup.py` takes a player's `.nup` and an empty folder to a playable game. A release ships it as
`engine/xc3_setup.py`, and the launcher (`launcher/`, `Aionios.exe`) is only its face: the window and
RecompLauncher's `prepare` / `start` steps all run the same commands.

```powershell
python tools\setup\xc3_setup.py prepare --game D:\dumps\xc3.nup --data D:\Aionios\recompdata
python tools\setup\xc3_setup.py play    --data D:\Aionios\recompdata
python tools\setup\xc3_setup.py shaders --data D:\Aionios\recompdata      # what the last run dumped
python tools\setup\xc3_setup.py status  --data D:\Aionios\recompdata      # one JSON object
python tools\setup\xc3_setup.py emit-env                                  # GAME_ENV, read by tools\run\play.ps1
```

Inside a release the tools are found next to it (`tools\python`, `tools\zig`, `tools\spirv_harness`,
`runtime\xc3_rt.lib`, `engine\{src,include,sites,shader}`). From a checkout, pass them one by one:
`--python --zig --harness --spirv-val --runtime --sites --stub --include --shader-tools --nxrecomp`.

## Stages of `prepare`

Each stage records what it was built from in `<data>/build.json` and is skipped when that still matches, so a second
run is nearly free and a stopped run continues. `complete` is written last; a release with a new `RECIPE` or a new
runtime DLL rebuilds what changed. Output follows RecompLauncher's protocol: `progress <0..1> <text>` lines,
`wrong-input game <reason>` for a copy that cannot be used, and the reason printed last before a non-zero exit.

| stage | what it does | output |
|---|---|---|
| check | reads the `.nup`'s table, checks `exefs/main`'s build id (3.0.0) and the data add-on | — |
| extract | streams every file out of the `.nup`, checking its SHA-256 (about 32 GB) | `cache/game/{exefs,romfs,dlc/<id>/romfs}` |
| lift | `python -m nxrecomp lift`, seven modules, `--game xc3ns2`, the sdk/rtld hook sites | `cache/build/lift` |
| compile | Zig, one process per translation unit | `cache/build/obj` |
| link | Zig: the stub + every object + `xc3_rt.lib`; the runtime DLLs go beside it | `bin/xc3_boot.exe` |
| shaders | `tools/shader/cache` on `bf3.ard` and the four DLC archives | `cache/shaders/spirv` |
| config | `nxrt.ini`, `save/`, `logs/` | `nxrt.ini` |

About 400 of the game's shaders are built at run time and exist in no file. The runtime dumps them while it runs
(`[nvn] dump_missing`), and `play` translates them after the game exits.

## Other files

| file | what |
|---|---|
| `check-env.ps1`, `doctor.ps1` | the developer toolchain check (versions, every pinned source in `deps.lock.json`) |
| `deps.lock.json` | pinned external sources and tool versions |
