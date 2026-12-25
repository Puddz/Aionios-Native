# Hook sites

The addresses the lifter turns into hooks, so that the `hook_add_entry` calls in `xc3/src/xc3_boot.cpp` have
somewhere to fire. One file per module.

| file | what it carries |
|---|---|
| `sites-main.txt` | the frame-rate gate (`0x71014433a0`), so `[display] fps_limit` 120 to 240 and unlocked can lift XC3's own 60 fps lock, and the camera's field of view (`0x7100016234`, `0x71000168f8`, `0x7100016a9c`) for `[xc3] fov`, and the three routines that plant the map's grass around the camera (`0x7101022160`, `0x7101022d00`, `0x7101023840`) for `[xc3] grass_distance`, and the dense carpet's settled range inside the second of them (`0x7101022dd8`) and the making of the grass cell pool (`0x7101060df8`, `0x7101060e8c`) for `[xc3] grass_dense_distance`, and the grass instance build (`0x7101029620`, its return `0x710102a228`) for `[xc3] grass_native` (`xc3/src/xc3_grass.cpp`), and the range at which a field item shows its model (`0x7100bfdb74`) for `[xc3] pickup_distance`, and the render view aspect and screen-width getter (`0x7100fcd1a8`, `0x710143c230`) for `[xc3] aspect` (`xc3/src/xc3_boot.cpp`), and the giving of items, Ether and Affinity Points (`0x710032f850`, `0x71003570b0`, `0x7100364e10`) for the cheats (`xc3/src/xc3_cheats.cpp`). XC2's main hooks point at unrelated XC3 code, so none were carried over |
| `sites-sdk.txt` | two, and they matter: the `nn::os` thread manager constructor and the VAMM address-region initialiser read state that the console's boot loader would have set up |
| `sites-rtld.txt` | one: `rtld+0x1470`, a flag-setting helper |

## How they are used

`tools/build/build.ps1` passes `--sites` to the lifter for every module, in this order:

1. `xc3/build/sites-<module>.txt` — yours, if you made one; it wins, so local experiments never touch this folder;
2. `xc3/sites/sites-<module>.txt` — this folder.

Without `--sites` the lifter emits no `nx_hook_entry` at all, and every hook in `xc3_boot.cpp` silently does
nothing — which is why these files ship with the repository instead of living in the git-ignored build tree.

## Format

```
entryhook <address>     # called when the function is entered
midhook   <address>     # called mid-function, where a return address is on the stack
```

Addresses are the guest's virtual addresses (`0x71xxxxxxxx` for `main`, `0x75` for `sdk`, `0x77` for `rtld`). The sdk and
rtld modules are byte-identical to XC2 NS2 3.0.1's, so their sites are the ones that project found.
`tools/analysis/symat.py` turns one into a name.

**ASCII only.** The lifter reads this file with the system's locale encoding; a non-ASCII byte in a comment fails
the lift with a `UnicodeDecodeError`.

## Patches

No instruction patch ships here: a `patch` line carries the original instruction word of the game, and this
repository contains no game bytes. If you need a patch of your own, put it in `xc3/build/sites-<module>.txt`:

```
patch <address> <original-word> <new-word>   # the lifter checks the original before replacing it
```
