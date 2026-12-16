# Crash Test for Colibri OS

A small test program that **crashes your own Colibri on purpose**, so you can
check the crash screen (kernel panic) and that programs are kept apart. Only
for your own system while it is being developed. Everything runs in memory:
**after a restart everything is clean again.**

## Installing

The package is on the stick at `COLIBRI/DESKTOP/crashtest.colibri`.

- **Double click** it in Colibri (on the desktop or in Files), or in the
  Terminal: `start installer /desktop/crashtest.colibri`
- Then type the **sudo password** (Colibri installs new programs only with the
  password). After that "Crash Test" is in the dock / menu.

## Good to know first: your Colibri is well protected

- A fault **in one program** (writing to memory that is not its own, dividing
  by zero, an instruction that does not exist) ends **only that program**. The
  kernel and everything else keep running: the kernel catches the fault in
  `user_fault()` and closes only the app.
- A program can crash the **whole** kernel on purpose **only with the sudo
  password** (syscall `SYS_CRASH`, `c_crash_test(C_CRASH_KERNEL)`). Without
  sudo it cannot.

That is why the program has two parts.

## What the buttons do

**Top: "Crash only this program (the kernel survives)"**

| Button             | What happens                                          |
|--------------------|-------------------------------------------------------|
| Null pointer       | writes to address 0 -> the kernel ends only this app  |
| Divide by 0        | divides by zero -> the kernel ends only this app      |
| Bad instruction    | runs `ud2` -> the kernel ends only this app           |

Then **only the window** closes. Colibri keeps running; just start the program
again. (The kernel log then says e.g. `Program crashtest: exception 14 ...`.)

**Bottom: "Crash all of Colibri (crash screen)"**

- Type the sudo password -> **"Crash Colibri NOW"**.
- The kernel then causes a real fault on purpose -> the **crash screen**
  appears ("Colibri had to stop", the dead hummingbird, the registers,
  *Enter = restart*, *F8 = emergency console*).
- If no sudo password is set yet, the program says so (set one first, when
  installing a program or with `sudo passwd` in the Terminal).

The Terminal can do the same: `sudo crash kernel`.

## Tested (in QEMU)

- The **app window** draws cleanly: `photos/app_window.png`.
- A **real kernel crash** was caused: `photos/crash_screen.png`.
  Kernel log: `... crashes the system on purpose (sudo crash)` ->
  `PANIC: Access to memory that is not there (page fault)`.
- The "only this app" crashes end only the program (kernel code
  `user_fault()`); the kernel keeps running.

## Cleaning up

Nothing to do: nothing is changed for good. The whole file tree is in memory,
a **restart** brings everything back. To remove the program: "Uninstall" in
the Installer.

## For later (a defender)

The Crash Test is no "malware", it is a crash tool. What a guard could notice:

- A program that calls **`SYS_CRASH`** wants to bring down the whole kernel.
  The kernel could log it or ask, even with sudo.
- Programs that crash strikingly often (many `user_fault` entries).
