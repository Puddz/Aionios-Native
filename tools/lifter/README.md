# The recompiler patches

`third_party/nxrecomp` is a **git-ignored checkout** of the upstream recompiler at the commit this build needs
(`e7a5a54`; see [docs/BUILD.md](../../docs/BUILD.md) section 2 - do not `git clone` it, the upstream rewrote its
history and the commit is no longer fetchable). This project changes that tree, and until these files existed those
changes lived only in the checkout and reached other machines by **repacking the release tarball**: not reviewable,
not diffable, not reproducible.

They are patch files now.

```powershell
pwsh -File tools/lifter/apply-patches.ps1          # apply what is missing (idempotent)
pwsh -File tools/lifter/apply-patches.ps1 -Check   # report only; exit 1 if something is missing
```

| patch | what |
|---|---|
| `0001-retail-301-instructions` | the retail NS2 programs use instruction families older builds did not: ARMv8.3 pointer authentication and MTE (as no-ops, pointers stay plain pointers), the ARMv8.1 `LDAPR` acquire loads, and half-precision SIMD lanes. Written for XC2 NS2 3.0.1 (whose `sdk` XC3 shares byte for byte; 2,734 `LDAPR` there). Also wraps two CFI values to the widths of `NxCfiRow`, which the parser hands over out of range and which failed to compile. |
| `0002-register-pac-forms` | the register forms of pointer authentication (`PACIA`..`AUTDZB`, `XPACD`) are no-ops. Tier 1 used to read them as `RBIT`/`REV16`/... because it ignored `opcode2`, so `PACIB x30, sp` in the sdk's `setjmp` became `x30 = REV16(xzr)` and the function trapped on its own check. XC3 3.0.0 crashed there on Continue with a save. Only the sdk has them (10 instructions). |
| `0003-mod0-header-range` | function discovery treats only words 0-1 and the MOD0 record as NSO header data. It used to drop every pointer, call and tail-call target below the END of MOD0, which in the retail modules sits at the end of `.text`, so whole modules lost them. Branch targets came back in a later pass; functions reached only through a pointer did not. The sdk's libjpeg NEON converters (16 of them, from `0x5bf50`) trapped when XC3 read a save's thumbnails. Only the sdk's lift changes (+46 functions). |
| `0004-hand-written-call` | `adr x30, <the instruction after the branch>; b target` is lifted as a call. Compilers emit `bl`; the code caves of mods and cheats write the call this way, and read as a tail call it never came back: the rest of the patched function was skipped with the stack pointer left moved (XC3 with the Unburger patch crashed at start). The unpatched programs have no such pair, so their lift is unchanged. |
| `0005-one-store-scalar` | a scalar result (`FMUL s0, ...`, `LDR`-free moves, conversions, `DUP s0, v1.s[2]`) is written to its 128-bit register with one store (`vlow32f` and friends in `ctx.h`). It used to clear the register and then store the low lane; a vector operation reading the register right after had to wait for both stores to leave the store buffer, because neither holds all 16 bytes. Same values. The `vlow*` helpers are only in this project's headers (`third_party/fefw-recomp/recomp/include`), so a lift made with this patch needs those. |

## What is NOT a patch

The recompiler's build also needs two files a bare checkout does not have: `recomp/scripts/nx_env.cmd` (its build
steps run `cmd /c scripts/nx_env.cmd <cmd...>`) and a `clang-cl.cmake` that finds LLVM where it is installed. Those
are **machine setup, not project changes** - they name local tool paths, which this repository does not carry (see the
personal-path invariant, and `AGENTS.md`).

## Adding one

Change the checkout, then `git -C third_party/nxrecomp diff -- <paths> > tools/lifter/patches/000N-<name>.patch`
(for new files, `git add -N` them first so the diff carries them, then `git reset` to leave the index alone).
The next one is register localization.

## What these patches have to do with the differential oracle

The instruction-level oracle (the inherited XC2 project's `tools/difftest`, not carried over) reported exactly 166 cases it cannot check,
in three families: `fneg v.8h` (FP16), `ldapr`/`ldaprb` (ARMv8.1 RCpc) and `stg` (MTE). **Those are the same three
families `0001` adds.** The reference is a Cortex-A57 model, which does not have them; the console does, and the
lifter had to learn them. So the 166 are a limit of the reference, not a defect in the lifted code - and the two
findings corroborate each other from opposite ends.
