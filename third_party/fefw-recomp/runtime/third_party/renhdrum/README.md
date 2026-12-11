# RenHDrum (vendored)

HD Rumble for real controllers, by Three-Dola: <https://github.com/trzz1214/RenHDrum>. Licence: MIT OR Apache-2.0
(`LICENSE-MIT`, `LICENSE-APACHE`); attributions in `NOTICE`.

| file | from | SHA-256 of the upstream file |
|---|---|---|
| `renhdrum.h` | release `v0.8.0` asset (same bytes as `include/renhdrum.h` at the tag) | `21d737f7de0c866d34e2698e2a47d49985728a0d068ec5c10f9ed60f03f38925` |
| `renhdrum_recomp_bridge.h` | `integrations/recomp-c/bridge/` at tag `v0.8.0` | `7e2743c1ffb5be4c7fec73d72e0de4d2f05bb292b847bcac36c57a4b8480a95f` |
| `renhdrum_recomp_bridge.c` | `integrations/recomp-c/bridge/` at tag `v0.8.0`, **changed** (below) | `da6206f392eb2f13fadbf4fa282312699fa633cffd1bf5f4f9c9c09df678a941` |
| `LICENSE-MIT`, `LICENSE-APACHE`, `NOTICE` | repository root at tag `v0.8.0` | |

Tag `v0.8.0` is commit `493dfddc7967bd184423d16b84287882e0e363ec`. The library itself, `renhdrum.dll`, is not in this
repository: `tools/build/fetch-renhdrum.ps1` downloads the author's prebuilt file and checks it against the hash in
`tools/setup/deps.lock.json`.

## The one change to the bridge

Upstream looks SDL's functions up in a loaded `SDL3.dll` (or `SDL2.dll`). This runtime links SDL3 statically, so there
is no such DLL. With `RH_HOST_SDL_SYMBOLS` defined (it is, in `cmake/gfx.cmake`):

- `init_sdl()` does not look for a module; it asks the host for each function by name through
  `void *hos_sdl_symbol(const char *name)` (new, defined in `src/gfx/hd_rumble.cpp`);
- the 64 lookups in `init_sdl()` go through `rh_load_sdl_proc`, which calls `hos_sdl_symbol`.

Without the define the file behaves as upstream's. Nothing else is changed. The host returns no address for
`SDL_PumpEvents` (the bridge would call it on its worker thread; events are pumped on the window's thread here) and
none for the three `SDL_HDRumbleSet*` functions (they exist only in an SDL built with RenHDrum's patches), so the
bridge uses its "Compatible" pacing for a Switch Pro Controller.

## Updating

Replace the three source files and `renhdrum.dll`'s entry in `deps.lock.json` from the same release (the bridge refuses
a DLL older than its header), re-apply the change above, and update the hashes in this file.
