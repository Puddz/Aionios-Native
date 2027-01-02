# Heroes' Vault (standalone)

The Heroes' Vault is the mission mode the Switch 2 Edition adds to the game. In the game it is reached from a
terminal, late in the story. The standalone starts it on its own: no main-game save, its own save folder, and its
own rules for what unlocks.

The normal game is not changed. Everything below is off unless the standalone is started.

## Starting it

- **Aionios.exe:** the button **Heroes' Vault (standalone)** beside **Play**. It is hidden until the launcher's
  setting **Heroes' Vault (standalone)** (under **Launcher**, with the advanced settings shown) is set to
  **Show the button**; that is `[launcher] show_vault = 1` in `launcher.ini`.
- **RecompLauncher:** the setting **Play starts** (under **Game**, with the advanced options shown) set to
  **Heroes' Vault (standalone)**. It adds `--vault` to what Play runs.
- **Command line:** `Aionios.exe --play --vault --data <folder>`.
- **Developer run:** `NXRT_XC3_VAULT=1` in the environment, or `[xc3] vault = true` in `nxrt.ini`.

Aionios.exe sets the switch for that run only. It writes no setting, so **Play** starts the normal game as before.
RecompLauncher remembers its **Play starts** setting, so there Play starts the Vault until it is set back to **The game**.

## What the player gets

- The Vault's top menu opens directly after the loading screen.
- **Missions:** one mission is open at the start. The others open as missions are cleared (table below). The
  Scenarios and Aionios modes open with their first stage.
- **Heroes:** the six main characters are there from the start. The other heroes join as the Vault's lifetime total
  of Build Points grows (list below). Spending points in the Build Crafter does not lower that total.
- **Notices:** each time the top menu opens, the game's own message window names the heroes that joined since the
  last time, the next hero, and the Build Points still missing. `[xc3] vault_notices = false` turns the window off.
- **Return** on the top menu saves and closes the standalone. There is no main game behind it to return to.

## Saves

The standalone's save folder is the normal one with `-vault` added: `save` becomes `save-vault`, beside it,
wherever the normal one is (`[fs] save_dir`, or the folder under `%APPDATA%` when that is not set). The normal
folder is not opened. `save-vault/vault_progress.bin` holds:

- the Vault's own progress block (0x340 bytes: ranks, high scores, clears, Build Points, Build Crafter levels);
- the game's one-bit flags (0x2000 bytes), which is where "this tutorial has been shown" lives;
- which heroes of the list the player has been told about.

It is written when something in it changes (checked about once a second) and on Return, to a temporary file that
then replaces the old one only when it was written whole. Deleting the file starts a new Vault. A file the
standalone cannot read is renamed to `vault_progress.bin.bad`, not overwritten. The file is not a main-game save
and cannot be loaded as one.

## Stage unlocks

A stage opens once this many stages have been cleared. The numbers are each stage's difficulty rating minus one,
so every stage can be reached by playing.

| Stage | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 14 | 15 | 16 | 17 | 18 | 19 | 20 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Clears needed | 0 | 1 | 1 | 2 | 3 | 4 | 5 | 5 | 1 | 5 | 6 | 3 | 7 | 5 | 9 | 9 | 8 | 7 | 9 | 9 |

To change it, edit `kClearsNeeded` in `xc3/src/xc3_vault.cpp` and rebuild `xc3_rt.dll`.

Stages 9, 12, 14 and 18 belong to Shimmer's quests in the main game, which puts Shimmer in the party until the
quest is done. The standalone has no quests, so it answers "done": those stages take any hero, like the others.

## Hero unlocks

**The list to edit is `kHeroes` in `xc3/src/xc3_vault.cpp`:** one line per hero with the game's character number,
the Build Points needed, and the name shown in the notice. Reorder the lines or change the numbers, then rebuild
`xc3_rt.dll`. Nothing else refers to the order, and the list need not be sorted by cost: a hero is open when the
total reaches that hero's own number, and the notice names the cheapest hero still locked as the next one.

| # | Hero | Build Points | Joins in the main game |
|---|---|---|---|
| 1 | Ethel | 1,000 | Chapter 3, "No Want of Courage" |
| 2 | Valdi | 2,500 | Chapter 3, "The Kind Right Hand" (story) |
| 3 | Zeon | 4,500 | Chapter 3, "Where The Heart Is" |
| 4 | Riku & Manana | 7,000 | Chapter 3, "A Nopon's Counsel" |
| 5 | Teach | 10,000 | Chapter 3, "Going Beyond Power" |
| 6 | Gray | 13,000 | Chapter 3, "A Gray Matter" |
| 7 | Isurd | 16,500 | Chapter 3, "Unwavering Resolve" |
| 8 | Juniper | 20,000 | Chapter 4, "Natural Selection" (story) |
| 9 | Ashera | 24,000 | Chapter 4, "The Wrath of Ashera" |
| 10 | Alexandria | 28,000 | from Chapter 3, "Her Reasons" (level 40) |
| 11 | Monica | 32,500 | Chapter 5, "Vandham's Heir" |
| 12 | Fiona | 37,000 | Chapter 5, "Transparent Dreams" |
| 13 | Triton | 42,000 | Chapter 5, "Doing It My Way" |
| 14 | Ghondor | 47,000 | Chapter 6 (story) |
| 15 | Miyabi | 52,500 | Chapter 6, "Side Story: Mio" (story) |
| 16 | Cammuravi | 58,000 | Chapter 6, "A Twist of Fate" |
| 17 | Segiri | 64,000 | Chapter 6, "Inhumanity" |
| 18 | Nia | 70,000 | after the story |
| 19 | Melia | 76,000 | after the story |
| 20 | Mwamba | 82,000 | Chapter 1 guest, never a registered hero |
| 21 | Ino | 86,000 | Expansion Pass wave 2 |
| 22 | Masha | 90,000 | Expansion Pass wave 3 |
| 23 | Shimmer | 94,000 | Switch 2 Edition, "The Light of Truth" |
| 24 | Shulk | 97,000 | Expansion Pass wave 4 |
| 25 | Rex | 100,000 | Expansion Pass wave 4 |

For scale: the first mission pays 1,100 to 2,200 Build Points by rank, plus a bonus.

### Where the order comes from, and where it is a choice

The order was read from the game's tables: the flow rows that add a hero to the party, the event and quest that
fire them, and the chapter each quest falls in. The data fixes the chapter. These points are choices:

- Inside chapters 3, 5 and 6 the order is the quests' recommended level. A quest's condition says when it becomes
  available, not when a player finishes it.
- Alexandria's quest is available from chapter 3 but is level 40, so she is placed after Juniper and Ashera.
- Ethel's quest has no story condition in the tables; chapter 3 follows from its level and its map.
- Nia before Melia is arbitrary: both need the same "story finished" flag.
- Mwamba is a guest in chapter 1 and never registered as a hero. He is placed with the late heroes.
- The Expansion Pass heroes and Shimmer are last, as asked, though Ino's quest has no story condition.

## How it works

All of it is in `xc3/src/xc3_vault.cpp`, as hooks on the game's own functions (`xc3/sites/sites-main.txt` lists
the addresses). No game file is changed or shipped.

| What | How |
|---|---|
| Direct entry | The game has a leftover start mode that skips the title screen and the saves and asks for Vault mission 1. The standalone selects it and answers that first request by opening the Vault's top menu. |
| Own save | `[fs] save_dir` gets `-vault` added before the game starts. The Vault's progress block is copied to and from `vault_progress.bin`. |
| Stages | Each stage's unlock condition in the game's table (in memory) is pointed at a condition number the standalone answers from the clear count. |
| Heroes | The game's "is this hero available in the Vault" question is answered from `kHeroes` and the Build Points. |
| Shimmer stages | The Vault's "is this quest done" question is answered yes, in the mission and in the mission list's confirmation. |
| Leaving | The top menu closing without a mission starting is Return: save, ask the window to close, and end the process if nothing has by the next frames. The game's "leave the Vault" function does the same. |
| Notices | The game's message window (the one that asks "Sortie as this Hero?") is opened with the standalone's text and one OK button. |

## Settings

| Setting | Default | Meaning |
|---|---|---|
| `[xc3] vault` | `false` | Start the standalone. The launcher's button sets it through the environment for one run. |
| `[xc3] chain_attack_speed` | `off` | The [Chain Attack and Vault animations](SETTINGS.md) setting also covers Vault Arts. Hold the speed-up button (`chain_attack_button`, X unless you choose another) with `2x` or `4x`, or choose `skip` for automatic acceleration. Movement, auto-attacks and upgrade choices keep their normal timing. |
| `[xc3] vault_menu_first` | `true` | `false` starts mission 1 directly, as the leftover start mode does (a diagnostic). |
| `[xc3] vault_notices` | `true` | The hero notice when the top menu opens. |

## What was measured

On test installs, driven by scripted input (2026-12-10 and 11). Runs were without a window unless said otherwise.
The launcher run, the 24-minute session, the last three heroes and the normal-game checks below were run on the
branch after `xc3-port` v0.1.18 was merged into it, in an install that the launcher of a package made from the
branch built from the `.nup` itself.

- **Launcher:** in that install the button in Aionios.exe was enabled and was clicked (through UI automation).
  The Vault opened in a window with no main-game save present, and Return ended the game by itself.
- **A session with no test aids,** 24 minutes on a brand-new Vault in that install, through the menus only:
  mission 1 cleared (+2,633 Build Points), the notice for Ethel and Valdi, a restart, a Build Crafter purchase,
  another restart, the first Scenario cleared (+3,252), the notice for Zeon. No guest trap, no host exception.
  An earlier 22-minute session on the hand-updated install went the same way except that its second mission was
  lost.
- **Every stage opened by play, with no test aids.** On another brand-new Vault a scripted player cleared nine
  stages (1, 2, 3, 5, 7, 8, 9, 10, 12) in 53 runs over about eleven hours. Every stage was chosen in the menu,
  every run ended at the test's time limit, and nothing but the standalone's own switch was set. It bought Build
  Crafter levels with the points it earned and replayed cleared stages for more. No run trapped.
- **Each of the 20 stages** was then chosen in the menu of that save and started: 14 Missions, 4 Scenarios and
  2 Aionios stages, none trapped. Stages 9 and 12, two of Shimmer's, are among the nine cleared.
- **Every hero by play.** The same save was played on to 133,920 Build Points in 30 more runs. The game's
  notices named every hero as the total passed that hero's number, ending with Shimmer, Shulk and Rex and
  "Every Hero is unlocked"; the roster then lists them all.
- **Not won:** stages 4, 6, 11, 13, 14 and 17 to 20 were each tried three times in those 30 runs, the last one
  or two with the whole build bought, and lost every time; the two Aionios stages (15, 16) were then played from the menu
  until the party fell, after about four and six minutes of their 30: each showed its result, paid its points
  (133,920 to 134,100 to 134,486) and went back to the Vault menu. An earlier pass that loaded stages directly by a test aid did win stage 4 once. See
  "For scale" below: this says what the test's player can do, not what the stages allow.
- Build Crafter levels bought in one launch were there in the next.
- The main game's save files had the same SHA-256 before and after all of it.
- The normal game: `tools/tests/settings_smoke.py` passes and its log has no line from the standalone;
  `tools/tests/render_bench.py` gives 4.60, 4.47 and 4.60 ms of render-thread time a frame on the merged build
  against 4.53, 4.53 and 4.62 ms before the change.
- The steps of the Windows build workflow (`.github/workflows/cpp-build.yml`) were run by hand on a Windows PC,
  because no Windows runner was available: the runtime, `nxrt_tests` and `xc3_rt.dll` build, and no unit test fails
  (936 pass, 31 are skipped for want of game data or a GPU).

For scale: the scripted player walks in a square on a timer and takes the first upgrade offered; it sees
nothing. Between missions the same loop walks through the menus, and in the Build Crafter it takes levels away
again, so it often fought with less than it had bought. It does not follow the target of a "protect the target"
mission.

Test aids, environment only: `XC3_VAULT_TEST_POINTS=<n>` (at least this many Build Points),
`XC3_VAULT_TEST_CLEARED=<n>` (the first n stages count as cleared), `XC3_VAULT_TEST_STAGE=<n>` (load that stage
at start instead of the menu), `XC3_VAULT_TEST_QUIT_AFTER_RESULT=1` (close when a mission's result
is written). They change the standalone's save like play would.

## Limits

- The notice text and the hero names in it are English, whatever language the game runs in.
- The top menu's own text for a locked mode still says "Unlocked by progressing the story".
- Main-game rewards a mission lists (items, bonus EXP) go nowhere: the standalone has no main game to hold them.
- The game's options file is not read in this start mode, so the game runs with its default options.
