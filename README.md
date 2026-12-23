# Colibri OS

A 64-bit operating system for ordinary PCs, written from scratch in C. It has its
own kernel, its own USB, disk and network drivers, its own windows and its own apps.
It starts from a USB stick and can install itself onto an SSD.

![The Colibri desktop](docs/bilder/schreibtisch.png)

**This is a hobby project.** It has been tested in the QEMU emulator and on very few
real PCs. Do not trust it with files you have no copy of. The installer writes to your
drives; "Replace ..." erases what is named there.

## What it can do

- **Windows and desktop:** dock, menu bar, notifications, light and dark look, glass look
- **Apps:** Files, Preview (shows pictures, PDFs, 3D models, program code and almost any other file), Text Editor, Terminal, Settings, Calculator, Birdwatcher (programs and
  sensors), PlayBird (game menu) and a Browser of its own with HTML, CSS and some JavaScript
- **More apps**, as separate downloads: PowerBird (slides), PageBird (text), CountBird (tables), SSH
  (other computers in a window, several at once), Streamer (this PC's screen on a Mac, see below) and
  Onyx (a Minecraft: Java Edition launcher with instances and mods; offline names for now)
- **Several users**, each with their own files, rights and password; the system itself
  (`/system`, `/apps`, `/drivers`) changes only with `sudo`
- **All processor cores**, separate memory for every program; a program that crashes ends alone
- **Drives:** USB sticks, NVMe SSDs and SATA drives; saving survives a power cut
- **Updates** from a USB stick, without losing accounts, files or settings
- **Network:** cable and Wi-Fi (Intel AX210)
- **Sound:** the PC's own sound chip (HDA), HDMI/DisplayPort through the graphics card, and USB headsets and
  speakers; any number of programs at once, with a limiter instead of crackling
- **Linux programs** run unchanged on Colibri's Linux layer (see [docs/SYSTEM-LAYER.md](docs/SYSTEM-LAYER.md)),
  with **runtimes** installed once and shared: Linux Base, GTK, X11, Sound, Media (FFmpeg), Python 3.13,
  Java 8, 17, 21 and 25, and **Firefox ESR** -- with videos (YouTube) and protected music and videos
  (Widevine, which Firefox fetches from Google itself)
- **Nvidia graphics cards** (RTX 20 and newer) with Nvidia's open driver: the picture through the card, and
  **Vulkan** for programs. The frosted glass can be drawn on the card (`sudo gpu-glass`): the same picture,
  about 1.6 ms for a whole 2560 x 1440 screen instead of 4 ms on all processor cores
- **Photos and videos of the screen** (Win+I), of all of it or a part; other programs see the screen only
  after you said yes, and the menu bar shows it
- **Remote login** over SSH, off from the start: only with a key, a new computer is added with a code
  (Settings, or `remote` in the Terminal). The other way round: `ssh`, `scp`, `ssh-copy-id` and `ssh-keygen`,
  with a full terminal, so `vim` or `top` over there work
- **Emergency console** (F8) that can repair the system after a crash

**Not there yet:** OpenGL and Vulkan windows for programs (games, Minecraft: so far only the glass uses
the card), Intel and AMD graphics, UDP for programs (only name lookups), Windows programs.
The card maker's Vulkan libraries are never part of Colibri: they have to be put onto the PC by hand for now.

## Try it

You need a PC with UEFI and an Intel or AMD 64-bit processor, and an **empty** USB stick.

1. Download **[the stick folder](../../archive/refs/heads/stick.zip)** (always the newest version; to look
   at it first: the branch [stick](../../tree/stick)).
2. Format the stick as FAT32 and copy the two folders `EFI` and `COLIBRI` from the ZIP onto it, at the top.
3. Switch off "Secure Boot" in the PC's firmware settings, then pick the stick in its boot menu.

The other apps lie on Colibri's desktop then: a double click installs them. Single versions are in the
[releases](../../releases); an app's `.COLIBRI` file goes into `COLIBRI/DESKTOP` on the stick.

## Packages

Every app and runtime that is not part of Colibri itself has a branch of its own here, with the newest
version of it: the `.colibri` file, what it is, and its checksum. Every package is **signed** with
Colibri's key: the installer shows "Checked by Colibri" and refuses one that was changed since.

<!-- packages -->
### Bird Office

| Package | Version | What it is | Size |
|---|---|---|---|
| [CountBird](../../tree/package/countbird) | 2.6 | Spreadsheets made simple: formulas with SUM, AVERAGE, IF and more, formats, sorting, undo and redo - saves as .count or .csv | 0.4 MB |
| [PageBird](../../tree/package/pagebird) | 2.8 | Write letters, homework and reports on real A4 pages: bold, italic, underline, fonts, sizes, colours, headings, lists, alignment, undo and redo | 0.3 MB |
| [PowerBird](../../tree/package/powerbird) | 2.9 | Make presentations like the real thing: slides, text, shapes and pictures, 7 designs, 14 transitions, animations and a Designer - and show them full screen | 0.4 MB |

### Tools

| Package | Version | What it is | Size |
|---|---|---|---|
| [SSH](../../tree/package/ssh) | 1.0 | Work on other computers: save them by name, sign in with one click, several at once, and copy files in both directions | 0.2 MB |
| [Streamer](../../tree/package/streamer) | 1.0 | Shows this PC's screen on your Mac, live and encrypted | 0.2 MB |

### Runtimes

| Package | Version | What it is | Size |
|---|---|---|---|
| [Firefox](../../tree/package/firefox) | 153.9.0esr-5 | The real Firefox from Mozilla, unchanged: the Linux build of Firefox ESR, running on Colibri's Linux layer | 300.4 MB |
| [GTK](../../tree/package/gtk) | 3.24.49-4 | For Linux programs with windows made with GTK (Firefox, GIMP, many tools): GTK 3 and the libraries they draw and write text with | 17.7 MB |
| [Java 17](../../tree/package/java-17) | 17.0.21-2 | Java 17 (LTS) for programs written in Java, e.g | 136.4 MB |
| [Java 21](../../tree/package/java-21) | 21.0.13-3 | Java 21 (LTS) for programs written in Java, e.g | 159.0 MB |
| [Java 25](../../tree/package/java-25) | 25.0.5-2 | Java 25 (LTS) for programs written in Java, e.g | 191.9 MB |
| [Java 8](../../tree/package/java-8) | 8.0.514-1 | Java 8 (LTS) for programs written in Java, e.g | 104.8 MB |
| [Linux Base](../../tree/package/linux) | 2.7 | What Linux programs need to start: glibc 2.41, the C++ library, glib, Wayland and keyboard layouts, the X11 libraries, FreeType and libpng, and the OpenGL and Vulkan loaders that hand a program to its graphics card's driver | 29.5 MB |
| [Media](../../tree/package/media) | 7.1.6-0+deb13u1 | Sound and video formats for Linux programs: FFmpeg with AAC, H.264, H.265, AV1, VP9, MP3, Opus and more | 124.7 MB |
| [Python](../../tree/package/python) | 3.13.18-4 | Python 3.13 for scripts and programs written in Python: python3 and python in the Terminal, pip for packages (python3 -m pip install --user NAME) | 47.3 MB |
| [Linux Sound](../../tree/package/sound) | 1.2.14-2 | Sound for Linux programs: ALSA's library (libasound) and PulseAudio's (apulse), as Firefox uses it | 1.4 MB |
| [X11](../../tree/package/x11) | 24.1.6-3.2 | For programs that only speak X11 (older games, Java Swing, many tools): Xwayland, the X server of the X.Org project | 13.4 MB |

### Tests

| Package | Version | What it is | Size |
|---|---|---|---|
| [Crash Test](../../tree/package/crashtest) | 1.2 | Crashes Colibri on purpose -- to check the crash screen (kernel panic via sudo) and program isolation | 0.1 MB |
| [Test Virus](../../tree/package/testvirus) | 1.2 | A HARMLESS test specimen (EICAR-style) to try out a defender -- signatures, spreading, mass writing, break-in and persistence attempts | 0.1 MB |

### Other

| Package | Version | What it is | Size |
|---|---|---|---|
| [Onyx](../../tree/package/onyx) | 1.3.2 | Every Minecraft version from Mojang, Fabric and mods from Modrinth in one click, sign-in with your Microsoft account (or an offline name) | 0.8 MB |
<!-- /packages -->

If a PC restarts again and again while Colibri starts, put an empty file
`COLIBRI/SYSTEM/onecore.txt` on the stick: Colibri then uses one processor core only. The log
is in `COLIBRI/SYSTEM/log.txt`. It can contain names of your network and devices: read it
before you show it to anyone.

## See the screen on a Mac

The app **Streamer** (`STREAMER.COLIBRI`) shows the PC's screen live on another computer, over
the same encrypted connection as `ssh`. The other computer begins; the person at the PC is asked
every time, sees in the menu bar that it runs, and can end it there or in the Streamer's window.
Whoever watches only watches: no mouse, no keyboard, no sound, no recording.

1. On the PC: install Streamer, and switch on Settings > Remote Login.
2. On the Mac, once (Streamer's own window shows these lines with the right name and address):

```bash
ssh NAME@ADDRESS cat /apps/streamer/data/viewer.py > viewer.py
```

3. Every time:

```bash
python3 viewer.py NAME
```

NAME is your name on the PC. The Mac looks for the PC in its own network and waits until it is there,
so it does not matter which of the two is on first. (In another network: `NAME@ADDRESS`.)
The first time it shows the PC's key (`SHA256:...`): compare it with Settings > Remote Login before you say yes.
Say yes at the PC, and the picture appears in the browser. `f` is full screen, `1` the actual size.
Closing the page ends the stream. A Mac that never signed in to the PC needs a key
(`ssh-keygen -t ed25519`) and, once, the code from Settings > Remote Login.

The script is [tools/colibri_viewer.py](tools/colibri_viewer.py). It needs Python 3.9, nothing to
install, and a browser with WebCodecs (Safari 16.4, Chrome 94, Firefox 130 or newer); it should also
run on Linux. Options: `-p PORT`, `-i KEY`, `-o OPTION` as with `ssh`, and `--no-browser` to only
print the link. The page is served to your own computer only, and only to who has the key in its link.

On a slow line it leaves out pictures and lowers the quality instead of falling behind. If the
connection breaks, it looks for the PC and connects again by itself, and the PC asks again.

## Build it

On a Mac with [Homebrew](https://brew.sh):

```bash
brew install llvm lld qemu
```

```bash
python3 -m pip install pillow
```

```bash
python3 build.py
```

```bash
python3 tools/run.py
```

The last command starts Colibri in QEMU. The finished stick is in `output/USB-Stick/`, and
`python3 tools/flash.py pc` puts it on a real one (**it erases that stick**; it shows the disk
and asks first).

Three parts need foreign source code that is not in this repository. Without it the build
leaves them out and goes on:

| Part | Put this into `extern.nosync/` |
|---|---|
| Browser | [QuickJS-ng](https://github.com/quickjs-ng/quickjs/releases) 0.18.0, the "amalgam" download, as `quickjs-ng/` |
| Wi-Fi | OpenBSD's kernel source as `openbsd/src/sys/`, and the two `iwlwifi-ty-a0-gf-a0` files from [linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git) as `intel-fw/` |
| Nvidia | run `tools/nvidia_core.sh` |

## Find your way

| Folder | What is in it |
|---|---|
| `kernel/` | the kernel; each file says at its top what it does |
| `sdk/` | the C library and Colibri's interface for apps. **Writing apps: [sdk/GUIDE.md](sdk/GUIDE.md)** |
| `apps/` | the apps, one folder each |
| `bin/` | the commands (`ls`, `cat`, `sudo` ...) |
| `drivers/` | the layers that let OpenBSD's Wi-Fi driver and Nvidia's open driver run on Colibri; `gpu-glass` (glass on the graphics card) |
| `runtimes/` | the runtimes (Linux Base, GTK, Firefox, Java ...): what each one is made of |
| `system/` | fonts and wallpapers |
| `tools/` | linker, stick writer, emulator start, release scripts |
| `docs/` | how the system layer works, pictures |

What changed in each version is in [CHANGELOG.md](CHANGELOG.md) (in German) and in English in
[RELEASE-NOTES.md](RELEASE-NOTES.md).

## Security

Colibri's own code (kernel, network, USB, file system, SSH, apps) is checked by its tests and by reading it;
there is no outside list of holes for it. For the code from others there is one:

```bash
python3 tools/security_check.py
```

It lists every part from others (the Debian packages the runtimes are made of, BearSSL, QuickJS-ng,
OpenBSD's Wi-Fi driver, Firefox, Java, Python, Nvidia's driver) in `output/sbom.json`, asks the open database
[OSV.dev](https://osv.dev) about the Debian packages (only their names and versions go out) and names the
pages to look at for the others. A hole nobody has published yet is in no list: what helps there is code
from others that is maintained, updating quickly, and programs that can do as little as possible.

## Licences

Colibri's own code has no licence yet: you are welcome to read it, all other rights stay
with the author.

Parts made by others keep their own licences:

| Part | Licence |
|---|---|
| DOOM (`apps/doom`), from doomgeneric | GPL 2, the shareware WAD by id Software |
| BearSSL (`crypto/bearssl`) | MIT |
| Monocypher (`crypto`) | BSD 2-clause or CC0 |
| uACPI (`drivers/acpi/uacpi`) | MIT |
| Fonts (`system/fonts`, `tools/fonts`) | see the licence file next to each font |
| only in the download: QuickJS-ng, Nvidia's open GPU kernel modules | MIT |
| only in the download: OpenBSD's Wi-Fi driver | ISC and BSD |
| only in the download: Intel's Wi-Fi firmware | [Intel's firmware licence](licenses/intel-wifi-firmware.txt) |
| the runtimes (separate packages): Debian 13's packages, Firefox ESR (Mozilla), Eclipse Temurin (Java), python-build-standalone | their own licences (GPL, LGPL, MPL 2.0, GPL 2 with Classpath exception, PSF and others) |

In Colibri itself the full texts are in `/system/licenses.txt`.
