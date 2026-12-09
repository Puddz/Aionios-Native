# Save states: design notes (not built)

Status: **nothing here is implemented.** These are notes for a later feasibility test, written 2026-12-09. Until
then a bug travels as a bug report (`BUG-REPORTS.md`).

A save state is the whole running game written to a file, so the exact moment can be loaded again, also after a
restart or on another PC. Its use here is showing a bug: save just before it happens and send the file.

## Where the idea comes from

The Astral Chain PC port has working save states (its `docs/save-states.md` and `astral_chain/runtime/savestate.h`).
What was read there:

- **Threads continue from their registers alone.** That port's game code runs inside one dispatcher loop keyed on the
  program counter (`execute(Cpu *c) { for(;;) ... }`). A thread's whole position is its `Cpu` struct plus game
  memory; nothing about where it is sits in the Windows stack.
- **Stopping the world.** F6 asks every game thread to park at its next supervisor or HLE call (`ss_park`); a thread
  in a blocking wait is already stopped. The coordinator is the game thread at its per-frame call.
- **Resuming.** A host thread cannot return into the frames it stopped in, so it starts the dispatcher again on top
  of its stack from the saved `Cpu` (`ss_enter` / `ss_resume`, with a `setjmp` base so repeated loads do not use up
  the stack). The old frames are abandoned.
- **Graphics.** The NVN host structs live in an arena at a fixed address, so they are copied in and out as a block.
  Vulkan objects are dropped and made again after a load (lower frame rate for some seconds).
- **Everything else by hand:** game memory as runs of pages, thread tables, stack maps, transfer memory, shared
  memory views, event objects and their signalled state, applet storage, the HID and clock pages. Sound is opened
  again and the buffers the game still waits for are reported as played. A state is refused while a save file is open.
- **Limits it documents:** the same release and the same render resolution only; 1 to 1.5 GB a state; off by
  default; loading a state and playing on overwrites the save with that state's progress.
- **Tests it has:** stop the threads and restart them as they are every n steps (`AC_SS_CYCLE`), and save or load at
  given steps.

## Why it does not carry over as it is

- **Threads keep their place in the Windows stack.** This port's translator turns each game function into a C
  function that calls the next one (`c->x[30] = ...; f_7101492a80(c);`). An F8 thread dump in the field shows 56
  threads with game call chains up to 23 deep. They cannot be restarted from registers as things stand.
- **The runtime was not built for it.** Kernel objects, file handles, audio and the Vulkan / DLSS / frame generation
  state are ordinary C++ heap objects: no fixed-address arena, no drop-and-remake path.
- **Size.** The game reserves a 12 GB heap. How much is in use in the field has not been measured; expect states
  larger than Astral Chain's.

## What it would take

1. **Threads that can be resumed.** Change the translator so a function can be entered again at any of its
   call-return points (all game state is already in `Ctx` and game memory; the C locals are temporaries inside one
   statement). On load, rebuild each thread's host stack by walking the game's own call chain and entering each
   function at its return point, down to the call the thread was parked at.
2. **Stop and restart the world as it is.** Park every game thread at its next supervisor or HLE call, throw the host
   stacks away, rebuild them, continue. Nothing is saved yet: this proves step 1, like `AC_SS_CYCLE`.
3. **Save and load in one session.** Game memory and thread contexts; the graphics objects stay alive.
4. **Load after a restart.** Make every graphics object again from the state; files, audio and the kernel tables.

Where step 1 can fail, to be looked at first:

- game code that calls the runtime which calls back into the game (thread entries, sort callbacks, hooks that use
  `dispatch_call`);
- fibers (the runtime answers `nn::os` fibers on the host);
- functions without a clean call chain (hand-written assembly, tail calls, `setjmp`);
- threads inside a runtime call that cannot be run again from its start.

Steps 1 and 2 are the feasibility test. Only if they hold is the rest worth starting. No estimate before that; it is
weeks of work, not days.

## As an option a player turns on

It can be optional, off by default, as it is in the Astral Chain port. Intended use: a bug shows every time, the
player closes the game, turns save states on, plays to the bug and saves there.

- The translator change of step 1 costs size and some speed, so it would be a **second translation of the game**,
  made the first time the option is turned on (a few minutes, like the first setup). Players who never turn it on
  keep the build they have.
- A state would only load in the same release with the option on, and most likely at the same render resolution.
- The option would take effect at the start of the game, not while it runs.
- Loading a state and playing on would overwrite the save with that state's progress; the launcher would need to keep
  a copy of the saves first.
- A state holds the game's memory, which is game data: it is sent privately, not posted.

## Tests to write first

- Restart-as-is every n frames for a whole route (title, load, field, menu, fight, cutscene) with no trap.
- Save at a frame, load at later frames of the same run, compare a screenshot.
- Save, quit, start again, load on the title screen.
