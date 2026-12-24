Aionios Native
==============

Xenoblade Chronicles 3 - Nintendo Switch 2 Edition, recompiled to run natively on Windows with Vulkan.

This package contains no game data. You need your own copy of the game, version 3.0.0, as a .nup file
(the dump includes the game's add-on content, which holds most of its data).

With RecompLauncher
-------------------
Add the game, pick your .nup when asked, and press Play. The launcher runs the setup for you.

On your own
-----------
1. Unpack this folder somewhere with about 45 GB free (the game is unpacked and built here, in recompdata\).
2. Run Aionios.exe.
3. Choose your .nup, press Build, and wait. The first build unpacks about 32 GB, translates and compiles the game
   (this is the long part: many minutes on a fast PC) and translates about 23,000 shaders.
   It also downloads the Zig compiler the game is compiled with (about 100 MB, from ziglang.org), so the PC needs
   an internet connection for the first build. The download is checked and kept in recompdata\cache\tools.
   If you close it, the next Build continues where it stopped.
4. Press Play. In game, F1 opens the overlay (window size, HDR, controls).

The .nup is only needed for the first build. A later release builds from the files unpacked in recompdata\cache\game,
so you can move the .nup off this PC. Keep a copy: it is needed again if that folder is deleted.

The first minutes in a new area can stutter while the game meets shaders it builds at run time. They are
translated when you quit, so the next session is smooth.

Your saves are in recompdata\save, the logs in recompdata\logs.

NVIDIA DLSS
-----------
XC3's Switch 2 Edition upscales with DLSS, and on an NVIDIA RTX card Aionios Native can use the real thing. Choose
"NVIDIA DLSS" as the upscaler in the launcher (or in the F1 overlay). NVIDIA's DLSS files are not part of this package:
they are downloaded once (about 58 MB) from NVIDIA's official Streamline release on GitHub, checked, and kept in
recompdata\bin\upscalers\streamline. nvngx_dlss.dll is under NVIDIA's own licence (nvngx_dlss.license.txt beside it).
Render quality picks the DLSS mode; Native is DLAA.

AMD FSR
-------
Two more choices in the same list. "AMD FSR 3.1" runs on any card. "AMD FSR 4" is for Radeon RX 6000 and newer; on
any other card the game uses FSR 3.1 instead and says so in the F1 overlay. AMD's files are not part of this package
either: they are downloaded once (about 35 MB) from AMD's own FidelityFX repository on GitHub, checked, and kept in
recompdata\bin\upscalers\fsr3, with AMD's licence beside them. "FSR sharpness" sharpens the picture afterwards.

Requirements
------------
Windows 10 or 11 (64-bit), a GPU with Vulkan 1.3 and up-to-date drivers, 16 GB of RAM (24 GB or more is better),
and about 45 GB of free disk space. A CPU with AVX2/FMA is used when present.

Command line (what RecompLauncher uses)
---------------------------------------
  Aionios.exe --prepare --game=<file.nup> [--data <folder>]    build, printing progress lines
  Aionios.exe --play [--data <folder>]                          play without the launcher window
  Aionios.exe --shaders [--data <folder>]                       translate shaders met during the last run

Licences: see licenses\. Aionios Native is free software under the GNU GPL v3 or later.
Not affiliated with Nintendo or Monolith Soft.
