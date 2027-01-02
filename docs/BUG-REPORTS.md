# Bug reports

Aionios Native has no save states yet. They are possible in a recompiled game when every thread can be continued from
its registers alone; this port's translator turns each game function into a C function that calls the next one, so a
thread's place is also held in the Windows stack, and the runtime keeps its graphics objects in the driver. Both would
have to be made restorable first.

## Optional private reports in F1

Open **F1** or press **Minus and Plus together** with the default bindings. Choose **Report**.
From Display, the left shoulder button goes straight to Report. No GitHub login is needed.
Reporting is optional. Opening this page or pressing F8 sends nothing.

- After a crash, relaunch once and select **Previous launch log**. For a Steam overlay crash, choose
  **Steam button / overlay crash**. The description is optional, so a controller is enough.
- For an issue in progress, select **Current launch log**. F8 records a local screenshot and thread details.
  You can attach those separately from the latest mark in this launch. Screenshots are unredacted.
- You can select both logs. **Review report** prepares a local snapshot with the category, note, chosen
  log text and optional F8 details. The preview identifies any screenshot by name and size.
  Long logs keep the beginning and end. Some private lines are filtered, but logs can still include
  identifying details, mod names, game events, build, hardware and driver information.
- **Include version, platform and build fingerprint** is off by default. It adds the installed version,
  package platform and one SHA-256 digest calculated from the report helper, setup script and runtime
  library. The preview shows all three values. A match can help identify a build but cannot prove its origin.
- Check the preview. Go back or close the menu to cancel. Only checking the consent box and choosing
  **Send report** transfers the snapshot over HTTPS to the project maintainer's private inbox at puddz.org.
  The service uses the source IP for rate limiting. Reports expire after seven days. It returns a reference ID.
  This form excludes save files, raw memory dumps, shader files and settings files.
- The inbox scans reports privately for malware. It rejects reports it cannot check. It rebuilds
  accepted PNG screenshots from their pixels and discards the original. Visible personal details remain.
  An integrity check protects stored reports against changes before review.
- A report can hold both logs, the thread details and the screenshot together. The limit is 12 MiB for the screenshot
  and 16 MiB compressed for everything. When a screenshot is larger, as at 4K, F8 also saves a half size copy and the
  report takes that one. If an attachment is still too large, omit it and preview again.
  There is no automatic retry. A missing receipt can also mean the response was lost.

The log can show focus, window and controller changes before a crash. When the launcher survives
the game process it also records abnormal exit codes or signals and, on Windows, which file the
system's own event log names for the crash ([Troubleshooting](TROUBLESHOOTING.md#the-game-closes-by-itself)).
Only the file's name, version and place go into the log. Windows' own error reporting works for the game as for
any other program: whether Windows sends its note of a crash to Microsoft is a setting of Windows. An abrupt shutdown may leave no diagnosis.
The launcher ZIP described below is a separate, more extensive local export.

## Reading a shortened play log

If RecompLauncher includes only the end of a play log, look for `report: @`. The number after
`@` is when the game recorded that fact, in seconds from the start of the log. Repeated lines with the same
sample time describe the same event. Heap usage and budgets are snapshots, so check the time before comparing
them with a crash. A Vulkan retry shows the original result followed by the retry result. Zero means success.

At the default log level, the game repeats the build, GPU, driver and available graphics and memory details
about every 96 KiB of output. It keeps the first out-of-memory sample, the first and latest submission retries,
and any queue stop or device loss. This writes to the existing log on your PC. It sends nothing automatically.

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
| `device-lost\` | when the graphics driver gave up on the game (the picture freezes or goes black): that session's log, settings and the driver's own data, for the last three times |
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
