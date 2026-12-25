# Aionios launcher

`Aionios.exe` is the program at the top of the release folder. It is a Tauri 2 app with two modes:

- **Window mode** (double-click): a single page with Setup (pick your `.nup`, build the game), Play, Settings
  (resolution, docked/handheld, render quality, upscaler, present mode, language) and Folders.
- **Command mode**, used by RecompLauncher through `recomplauncher.json`:
  - `Aionios.exe --prepare --game=<file.nup> --data <folder>` builds the game, printing `progress <0-1> <text>` lines
    and `wrong-input game <reason>` when the file is not version 3.0.0.
  - `Aionios.exe --play --data <folder>` starts the game.
  - `Aionios.exe --shaders --data <folder>` translates shaders the game reported missing.
- **Desktop shortcut** (`src-tauri/src/shortcut.rs`): **Create desktop shortcut**, or `Aionios.exe --make-shortcut [--to <folder>]`, makes one
  that runs `Aionios.exe --quick`. That starts the game without the window. The window opens instead when Shift is held, when the
  game or a mod's code has to be built first, or when the game ends with an error.

Both modes run the same engine, `engine/xc3_setup.py`, with the bundled Python. The launcher ships no game files and
only writes under its own folder (`recompdata` by default, or `RECOMPLAUNCHER_DATA` when RecompLauncher sets it).

- Build: `pwsh tools\build\build-launcher.ps1` (needs Node, the MSVC Rust toolchain and the Visual Studio build
  tools). The exe is `src-tauri/target/release/Aionios.exe`. Do not ship an exe from a bare `cargo build`: it is a
  development build that loads its page from `localhost` and keeps the builder's folders in its panic messages.
- Package: `pwsh tools\build\make-package.ps1` puts the exe, `recomplauncher.json`, the engine, the runtime and the
  bundled tools into `xc3\build\package\Aionios-Native-v<version>-Windows-x64` and zips it.
- The icon is drawn by `icon/make_icon.py` (no outside artwork); `npx tauri icon icon/icon.png -o src-tauri/icons`
  makes the sizes.

The order new launcher options will be added in is in [ROADMAP.md](ROADMAP.md).
