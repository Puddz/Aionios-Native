# Bug reports

Aionios Native has no save states. An emulator can freeze a whole console because the console is data it owns. Here the
game runs as native code: each of its threads lives in a Windows thread's stack, and its graphics objects live in the
GPU driver. Neither can be written to a file and brought back.

What travels instead is everything needed to stand in the same place again and see the same thing.

## Making one

1. When something looks wrong in the game, press **F8**. It keeps a screenshot and what every thread was doing at that
   moment (`recompdata\reports\marks`), and writes a `BUG MARK` line into the log. Press it as often as you like.
2. If the game lets you, **save** near the problem. A save made right before a fight or a cutscene lets the same moment be
   played again.
3. In the launcher: **Bug report**, type what went wrong, **Make a bug report**. (Or `Aionios.exe --bug-report`.)

The zip appears in `recompdata\reports`. It holds:

| Part | What it is for |
| --- | --- |
| `report.txt` | version, game build, your note |
| `save\` | your save files, to load the same place |
| `settings\` | `nxrt.ini`, `controls.ini`: the same resolution, upscaler, frame rate |
| `logs\` | the last three play logs and the setup log |
| `reports\` | crash, freeze and device-lost reports the game wrote |
| `marks\` | the F8 screenshots and thread states |

The install folder and your Windows user name are replaced with `<data>`, `<app>` and `<user>` in every text file. Your
save files are included as they are.

A crash or a freeze needs no F8: the game writes its own report, and the next bug report picks it up.

## Loading one (for whoever fixes the bug)

```
tools\python\python.exe engine\xc3_setup.py load-report --data <data folder> report.zip
```

puts the report's saves and settings into that data folder (`--keep-settings`: the saves only). What was there is moved
to `reports\before-<time>`. For a scripted run, `MARK@<seconds>` in `XC2_PRESS` makes the same mark F8 does.
