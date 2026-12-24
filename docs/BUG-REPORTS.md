# Bug reports

Aionios Native has no save states yet. They are possible in a recompiled game when every thread can be continued from
its registers alone; this port's translator turns each game function into a C function that calls the next one, so a
thread's place is also held in the Windows stack, and the runtime keeps its graphics objects in the driver. Both would
have to be made restorable first.

What travels until then is everything needed to stand in the same place again and see the same thing.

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
| `shaders\` | shader combinations your game met that the shipped list lacks (see below) |

The install folder and your Windows user name are replaced with `<data>`, `<app>` and `<user>` in every text file. Your
save files are included as they are.

A crash or a freeze needs no F8: the game writes its own report, and the next bug report picks it up.

### The shader combinations

The game freezes for a moment when it meets a combination of shaders for the first time. A release brings a list of the
known ones, so that your PC can prepare them ahead. If your game met others, the report carries them in
`shaders\pipeline_keys.bin`, and **they may be added to the list every player gets** in a later release.

The file holds shader hashes and drawing settings (formats, blending, vertex layout). It holds nothing about you, your
PC or your save, and nothing of the game's own files. Nothing is sent by itself: it only leaves your PC when you share
the zip. If you do not want to share it, delete the `shaders` folder from the zip first; the report works without it.

## Loading one (for whoever fixes the bug)

```
tools\python\python.exe engine\xc3_setup.py load-report --data <data folder> report.zip
```

puts the report's saves and settings into that data folder (`--keep-settings`: the saves only). What was there is moved
to `reports\before-<time>`. For a scripted run, `MARK@<seconds>` in `XC2_PRESS` makes the same mark F8 does.
