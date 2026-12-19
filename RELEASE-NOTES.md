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
