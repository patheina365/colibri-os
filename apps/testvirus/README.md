# Test Virus for Colibri OS

A **harmless** test specimen -- meant for trying out a defender/guard, just
like the well-known EICAR test file for real antivirus programs. It only runs
on Colibri OS (its own `.colibri` format, its own syscalls) and cannot do
anything anywhere else.

> **Important:** Colibri has (for now) **no** defender yet. This test virus is
> the victim program you can try a later defender against.

## Installing and starting

1. **Double click** `testvirus.colibri` on the desktop or in Files (or in the
   Terminal: `start installer /desktop/testvirus.colibri`).
2. The installer asks for the **sudo password** (packages may only go to `/apps`
   with it).
3. Then open the app **"Test Virus"** from the dock or the start panel.

On start it runs through once and shows everything in a window log.

## What it does (all harmless)

By default it only touches its own folder **`/TESTVIRUS`**:

| # | Behaviour | What a real virus does with it |
|---|-----------|-------------------------------|
| 1 | Write a **signature** (`/TESTVIRUS/signature.txt`) | a unique fingerprint |
| 2 | **Spread**: 4 copies with bait names (Invoice.app …) | copy itself around |
| 3 | **Mass write**: 30 `*.locked` files + ransom note | extortion (ransomware) |
| 4 | Try to **break in** to `/apps` | settle into the system |
| 5 | Write an **autostart** entry | come back on every boot |
| 6 | **Dangerous calls** (crash, power off, kill other apps) | damage / lockout |

**Step 4** is refused by the kernel without sudo -- that is good and intended.
**Step 6** is only *shown*, never executed.

## Cleaning up

- The **"Clean up"** button in the window deletes `/TESTVIRUS` at once.
- A **restart** brings everything back at the latest (Colibri's file tree is in
  memory).

## The flag `REALLY_DELETE` (in `testvirus.c`)

- `0` (default): only the sandbox `/TESTVIRUS` is touched.
- `1`: step 3 also overwrites your **real** files in `/documents` with ransom
  notes. Thanks to the in-memory file tree everything is back after a restart
  anyway. Crash / power off / killing other apps stay **always** only shown.

After changing it, rebuild: `python3 build.py` (the package lands again under
`output/USB-Stick/COLIBRI/DESKTOP/testvirus.colibri`).

## How a defender can detect it

- **Signature search** in program files (`*.app`) and in files: the string
  `COLIBRI-TESTVIRUS-HARMLESS-NOT-REAL-5F3A9C2E-DO-NOT-PANIC` and the standard
  EICAR string.
- **Behaviour**: very many new files in a short time, extension `.locked`, write
  attempts on `/apps`, changes to `/system/autostart.txt`, self-copies with
  bait names.

## Files

- `testvirus.c` -- the program
- `package.json`, `name.txt`, `icon.png` -- for the package / install
- `photos/virus_running.png` -- screenshot from the QEMU test
