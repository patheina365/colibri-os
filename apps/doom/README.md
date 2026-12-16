# DOOM on Colibri OS

The original DOOM (the free shareware episode) runs as an ordinary Colibri
program in a window. It is built on **doomgeneric** (the free DOOM source,
GPL 2), the same version as the old TOOBAD-OS port.

## Installing

The package is on the stick at `COLIBRI/DESKTOP/doom.colibri` (about 4.6 MB,
the WAD file is already inside).

- **Double click** it in Colibri, or in the Terminal: `start installer /desktop/doom.colibri`
- Type the sudo password -> DOOM is installed and starts from the dock.

## Controls

| What | Keys | Mouse |
|---|---|---|
| Move | Up/Down arrow or W/S | right button = forward |
| Turn | Left/Right arrow | move left/right |
| Strafe | A/D or **Alt + arrows** | middle button + move |
| Fire | **Ctrl** or F | left button |
| Run | **Shift** (always-run is on anyway) | |
| Door/switch | Space or E | |
| Select weapon | 1-7 | |
| Map | Tab | Menu: Esc |

**Real hold detection.** The kernel now reports press **and** release
(`EV_KEY_UP`) as well as Shift/Ctrl/Alt on their own (`EV_MODS`, kernel commit
`d7efaf5` from the main session). That is why the controls are clean: a key
counts as held exactly between press and release -- no more guessing. This also
makes the classic DOOM keys work: **Ctrl = fire, Shift = run, Alt = strafe.**
On focus loss (switching windows) all keys are treated as released, so nothing
"sticks".

## Saving

DOOM puts its configuration and savegames in **`/documents/doom/`** (Colibri
resolves that to the user folder `…/documents/doom`). On start the app creates
the folder and changes into it; after that `.default.cfg` and the savegames
under `.savegame/` land there. So everything is in one fixed, findable place
instead of the random launch directory. In the test the startup log confirms:
`DOOM: config and saves in /users/Colibri/documents/doom`.

## Tested (in QEMU, isolated)

- The title screen appears in the window "DOOM Shareware" (screenshot
  `photos/title.png`).
- Started a real game through the menu with Enter: **E1M1** with the full view
  and HUD (screenshot `photos/gameplay.png`).
- **Fire tested:** key -> one shot, ammo 50 -> 49. So the real key detection
  (press/release) reaches the game cleanly.
- Note: because several Colibri sessions share the same project folder, I tested
  against a **private copy** of the stick, otherwise the test files overwrite
  each other.

## Not included yet / honest limits

- **No sound** (like the old port).
- In QEMU the CPU does everything on its own; on real hardware it runs smoother.

## What is where

- `*.c` / `*.h` (except `doomgeneric_colibri.c`): the free DOOM source
  (doomgeneric by ozkl, GPL 2 -- see `DOOMGENERIC-LICENSE`), unchanged.
- `doomgeneric_colibri.c`: the Colibri layer (window, picture, keys, mouse,
  clock, WAD lookup, start).
- `data/DOOM1.WAD`: the free shareware game data.

(Note: DOOM needs `inttypes.h`, which Colibri's SDK did not have before. The
tiny replacement now lives centrally at `sdk/include/inttypes.h`, so every
program can use it.)
