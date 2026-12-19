# Colibri OS release notes

What is new in each version, in English: the text of each GitHub release (tools/release.py and
tools/publish.py read it from here). The owner's own notes, in German, are in CHANGELOG.md.

## 0.8.0.0

A big version: Linux programs get real windows, and Colibri has services.

- **Wayland is part of the system.** Linux programs that speak Wayland get real Colibri windows with a title,
  mouse and keyboard.
- **New X11 runtime (24 MB)** with Xwayland and the X11 libraries for older programs. Xwayland starts only when an
  X11 program connects. A small window manager gives X11 windows their title and close button.
  **pygame windows work** (through X11): drawing, text, mouse and keys.
- **Services.** Every package can bring services in `service.txt` and say when they start: always, when an app
  needs them, or when a program connects. The desktop, the taskbar and Wayland are services now and restart when
  they fail.
- **`services`** in the Terminal lists them; `sudo services start|stop|off|on NAME` controls them. Settings has the
  same under General › Autostart & Services.
- **Crash fixed:** the first write into a file loaded from the stick (such as an 8 MB disk image) got too little
  room, and the kernel copied the whole file over other memory, which crashed the program and then the kernel.
- **For Linux programs:** real `fork`, `select`, local (Unix) sockets with file passing, `link`, `fallocate`, and
  128 open files per program instead of 32.
- **Fixed:** Python `subprocess` with input hung forever; `fdopen` on pipes failed.
- Linux Base is now 2.1 (with the Wayland libraries); please reinstall it.
- Not yet: glass off by default, loading the stick in the background, 3D (Mesa).

## 0.9.0.0

A big version: memory rebuilt, nothing crashes any more because memory is full, and many wishes from 0.8.0.0.

**Memory**
- **Full memory is no crash any more.** A program that needs more waits; a window lists every program with
  what it uses, "End" gives the memory back. Ctrl+Shift+Esc opens it any time, a warning comes at 90 %.
- **Memory squeezing:** when it gets short, pages nobody touched lately are packed (like macOS and Windows).
  A test PC with 892 MB held 1040 MB of data, every byte came back.
- **Programs share files' pages:** four Pythons at once take 44 MB instead of 106 MB.
- **fork copies a page only when it changes:** three children of a 50 MB Python cost 4 MB instead of 150 MB.
- **Nothing on the stick is left out:** everything over 512 MB used to be skipped at the start. Now the system
  always comes, the rest while it fits into half the memory, and every other file when it is first opened.
- **Crash fixed:** writing into a file from the stick overwrote other memory.

**Security**
- A user without the sudo right got sudo when the main user had no password. Closed.
- Putting something into a system folder asks for the password.

**Drivers:** Wi-Fi and saving to the stick run in their own workers; the screen no longer stops while they wait.

**Files:** copy and paste, drag and drop (also with the touchpad), dropping a file into the Terminal types its
path, pictures in the wallpapers folder become wallpapers. New `bytes` command; Preview is simpler.

**Look:** new buttons everywhere, sliding switches, a round back arrow, Settings with a colour per page and
symbols on the rows, a window of its own to add a user, a wallpaper step in the first setup, a dock size
setting, animations on the lock screen.

**Runtimes:** Python 3.13.18-4, Linux Base 2.2, X11 24.1.6-2, Java 21.0.13-3 -- please reinstall (packages
wrote every file name in small letters before, so Python missed e.g. xml.dom.minidom).
