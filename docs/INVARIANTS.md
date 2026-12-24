# Project invariants

Three rules the project holds itself to. They are not style preferences: breaking one has cost a session's
work, a corrupted cache or a lost build in the past.

The rules are checked, not just written: `python tools/ci/check_invariants.py` runs locally, a git hook refuses a
commit that breaks them (`pwsh -File tools/ci/install-git-hooks.ps1`), and CI runs the same checks.

## 1. The game runs in a single instance, owned by the operator

The game runs on the operator's machine, in one instance, and the operator decides when it starts and stops.
Automation must **not** terminate or restart it. Read-only access to logs and snapshots is unrestricted at any
time. Any experiment that needs a different launch configuration is prepared as a command and run by the
operator; after the process exits, the next launch waits about 25 seconds (the runtime releases the mapping
lazily).

## 2. The shader cache is append-only

The translated shader cache is only ever added to. It is not rebuilt or deleted: a rebuild costs the whole corpus
(about 23,000 programs from `bf3.ard` and the DLC archives) and loses the blocks that only arrive at run time.
`tools/shader/cache/build_cache.py` translates only what the cache is missing.

## 3. No game data, lifted code, shader cache or keys are committed or released

The repository contains tooling, runtime code and documentation only. The game's files, the C++ the lift
produces from them, the shader cache built from them and any key material stay on the machine that owns the
game. Game-derived builds (`xc3_boot.exe` and the lifted code) are not distributed: a release ships only the
launcher, the setup engine, the generic runtime (`xc3_rt.dll`) and the build toolchain, and everything embedding
lifted game code is built on the player's PC from their own `.nup`.

### Where that rule has an edge: the hook tables

`xc3/sites/sites-<module>.txt` is tracked, and it lists addresses inside the game. Those addresses cannot be
found without the game's files, so by the letter of the rule they would be private. They stay public because
the alternative is worse: without them the lifter emits no hook at all, every `hook_add_entry` in
`xc3_boot.cpp` silently does nothing, and a fresh clone builds a binary that runs but cannot be diagnosed or
tuned.

The line is **bytes**. An `entryhook` or `midhook` line is an address and a name — no game bytes. A `patch`
line carries the instruction word it expects and the one it writes, which is the game's own code, so those
belong in the untracked `xc3/build/sites-<module>.txt`. `check_invariants.py` enforces it.

### Where that rule has an edge: the pipeline list

`tools/setup/pipelines.seed` is tracked and ships in a release (the owner's decision, 2026-12-24). It says which of the
game's shaders are drawn together and with which drawing state, so that a new player's PC can build those pipelines at
the start instead of freezing for a moment in each new place. It was recorded while playing, so it could not be made
without the game. The line is the same one, **bytes**: a record is up to three 64-bit hashes and plain Vulkan state
(formats, blend factors, vertex layout, topology). No shader code, translated or not, no picture, sound or text goes in,
and nothing that says who recorded it. `tools/setup/pipeline_seed.py` is the only way in: it drops every record that is
not made of exactly that.

### Where that rule has an edge: the runtime's linker map

`xc3_rt.map` ships in a release beside `xc3_rt.dll`, because nearly every frame of a freeze report is inside that
DLL and the exe is Zig-linked with no map of its own: without it a player's report is a list of offsets. It is the
symbol table of our own binary, and the line is the one the hook tables use — names and addresses of code we ship
anyway, no game bytes and no lifted function names.
