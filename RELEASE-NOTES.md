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

## 0.9.0.1

A small version: the cleanliness check of 0.9.0.0 and the Nvidia hang.

- **Nvidia:** the hang in stage 3a (reading the screens) on the RTX 5060 is fixed: a card interrupt kept the GPU lock
  until its second part ran, and that part waited for the step that needed the lock. Applies to every card of this
  driver. Not tested on the real PC yet.
- **Data loss fixed:** renaming a folder whose files were still on the stick lost them. A deletion that cannot be
  noted for the stick no longer happens instead of being lost silently.
- `cp a.txt A.TXT` deleted the file (the file system ignores case).
- A file a program writes all the time no longer keeps saving going for ever.
- **One watchdog for every driver:** a hanging Wi-Fi driver is stopped, everything else goes on.
- Installing onto the SSD copies the current state.
- Switches in long lists no longer slide for ever; a resting thumb no longer halves the touchpad speed.
- Clean-up: clickable rows, picture shrinking, PNG saving, dropping files and more exist once in the SDK instead of
  in many copies. The wallpaper picker shows up to 64 pictures and notices new ones.

## 0.9.1.0

Big files, files over SSH, the internet for Linux programs, and a more even look.

- **Big files:** files live in their own address area; the 256 MB limit is gone. Big files on the stick are read
  piece by piece instead of whole (a 600 MB file works with 380 MB free). Moving a stick file moves only its entry.
- **SSH copies files both ways:** SFTP (what FileZilla, Cyberduck, WinSCP and today's scp use) and the classic scp
  protocol (`scp -O`, folders with `-r`), with the signed-in person's rights.
- **Internet for Linux programs:** name lookups work (getaddrinfo asks for IPv4 and IPv6 at once), and HTTPS is
  trusted through one system-wide root certificate file, `/system/certs/roots.pem`.
- **Terminal:** `TERM=colibri` has a terminfo entry, so ncurses programs and Python's prompt get colours and history.
- **One password window:** every app asks for the sudo password in the same small window in front, including drops
  onto the desktop.
- **Desktop:** an app shortcut's menu says "Remove from Desktop".
- **Buttons:** flat and softly rounded like the cards and fields, in every app.

## 0.9.1.1

- **No more short freezes:** the big kernel lock is fair now (ticket order). On a 12-core PC a core waited over
  100 ms while nobody held the lock longer than 15 ms.
- **Drivers don't stop each other:** each driver worker (WiFi, Nvidia, stick saving, battery) runs on its own
  core; while the Nvidia driver started the card, the WiFi stood still before.
- **HTTPS for every app:** the Browser's HTTP(S) client and TLS (BearSSL) moved into the SDK (`c_fetch_*`);
  `curl` speaks https; one root certificate file, `/system/certs/roots.pem`, for Colibri apps and Linux programs.

## 0.9.1.2

- **Nvidia stage 3b (new, for testing):** `sudo gpu nvidia show` shows the picture through the card's own
  driver, in the fastest refresh rate of the current resolution. If a step fails, the old picture stays.
- **Switches slide once** even when they show a system state (WiFi, services).
- **1024 open files per program**, like Linux.
- The crash vault in graphics memory is no longer used once the Nvidia driver owns the card.

## 0.9.1.3

- **Nvidia stage 3b:** the picture's memory is allocated without display caching (like nvidia-drm's dumb buffers);
  the screen stayed black because the display engine kept its first picture. The report also says whether the
  processor reaches the picture's memory.

## 0.9.1.4

- **Nvidia stage 3b, debugging:** the monitor's own mode first; four test bars for 5 seconds; the flip result in
  the report.
- **No stutter while saving to the stick:** the saving worker waits 20 us between looks at the USB chip instead of
  taking the kernel lock non-stop.

## 0.9.1.5

- **Nvidia stage 3b:** the layer's colour matrix is the identity (it was all zeros: every colour came out black).

## 0.9.2.0

- **Birdwatcher:** every core on its own; memory split into programs, files, system and packed; a network
  page (in/out as graphs); drives with how saving to the stick goes; drivers with their helpers and cores,
  the graphics card and the services.
- **Commands:** `free` shows where memory goes; `disks` shows saving to the stick.
- **Shared file mappings:** MAP_SHARED with write goes into the file itself (SQLite WAL, LMDB, caches).
- **ftruncate** can make a file longer.
- **Scripts:** `sh FILE` runs a script line by line.

## 0.9.2.1

- **Lost keys and clicks fixed:** back to the plain kernel lock; the ticket lock made the screen's core hold it
  for up to 250 ms.
- **Onyx 1.0, a Minecraft launcher for Colibri:** versions, Fabric with Fabric API, mods from Modrinth,
  instances, offline names; everything also as the `onyx` command. The game runs until it opens its window
  (OpenGL is still missing).
- **Apps can bring Terminal commands** (/apps/<app>/bin, found by the Terminal, SSH and PATH).
- **App subtitles** under their names.
- **Firefox** (Mozilla's own build) as an app: Wikipedia and YouTube render, with sound; much general work in the
  Linux layer (shared memory, /proc, Wayland subsurfaces, a GTK runtime, sound for Linux programs). Not yet tested
  on real hardware.
- **Sound:** an Intel HD Audio driver and the `sound` command.
- **2048 threads** system-wide instead of 256.
- **Name lookups for Linux programs fixed** (FIONREAD on UDP).

## 0.9.3.0

- **Java 8, 17, 21 and 25 side by side.** Programs ask the system for a Java version ("java 8", "java>=21").
  When it is missing, Colibri asks whether to download it: size and source are shown, the package is signed and
  checked, then the sudo password and the install. This works for every runtime, not only Java. In the Terminal:
  `runtimes find java 8`, `runtimes need java 25`; `java` is always the newest one installed.
- **Onyx 1.1** takes the Java that Mojang names for each Minecraft version and asks for it when it is missing.
- **CountBird 2.5:** the formula engine is its own file and is tested on the host (41 checks). Fixed on the way:
  `DATE()` counted with the machine's time zone and could be one day off.
- **Cleaned up:** every duplicate from the code review now exists once (Wi-Fi joining, Undo in PageBird 2.8 and
  PowerBird 2.9, byte and UTF-8 helpers shared by kernel and programs, the viewer skeleton, driver helpers, button
  widths, sorting); dead boot code removed.
- **Downloads over 48 MB** are possible for programs now (with progress).

## 0.9.3.1

- **Nvidia, picture through the card (stage 3b):** the output strength (olutFpNormScale) was 0. Every full mode
  set sends it to the card, so every pixel became black (monitor on, picture black). It is full strength now, as in
  nvidia-drm. Not yet tested on real hardware.

## 0.9.3.2

- **The emergency console needs no graphics driver:** when a driver shows the picture (e.g. Nvidia after
  `sudo gpu nvidia show`), opening the console (hold F8 for 5 seconds) makes it give the screen back to the
  firmware's plain picture, so the console shows even when the card's picture stays black. Built generally:
  every driver that takes the screen says how to give it back. After a crash the driver is not asked (it may be
  the cause). Not yet tested on real hardware.

## 0.9.3.3

- **Nvidia: the picture through the card is visible** (since 0.9.3.1), but red and blue were swapped: Colibri gave
  the card's picture memory the wrong colour order. Fixed.

## 0.9.3.4

- **Glass much faster on big screens:** on fine screens (from 2560 x 1440) the glass is worked out on an eighth
  instead of a quarter (same look, a quarter of the work), tinted on the small picture, and each row is mixed only
  once when scaling up. In the emulator at 2560 x 1600: 260 ms -> 100 ms for a whole screen of glass.
- **Nvidia: the picture in the card's memory is written fast** (write-combining like the firmware's screen instead
  of uncached).

## 0.9.3.5

- **Glass is shared between cores:** the other cores help the screen's core shrink and scale up (each takes the
  next piece). They sleep while nothing moves and stay awake for 0.3 s after the last picture. At start Colibri
  measures with and without helpers and keeps the faster way. In the emulator with 4 cores: 104 -> 36 ms for a
  whole screen of glass at 2560 x 1600.

## 0.9.3.6

- **Programs can talk to the Nvidia card (a first step towards Vulkan/OpenGL):** once the driver has started the
  card there are `/dev/nvidiactl`, `/dev/nvidia0` and `/proc/driver/nvidia/version` as on Linux. Programs' ioctls
  go through the driver's worker to Nvidia's core, card memory can be mapped, events arrive. Nvidia's own
  Vulkan/OpenGL libraries are not included. Not yet tested on real hardware.
- **Notifications** are over the apps, under the bar's menus.

## 0.9.3.7

- **Firefox starts again:** Linux Base 2.4 has the C++ library, glib and zlib (2.3 was built without them).
  Firefox and GTK now need Linux Base 2.4 or newer.
- **Installer:** accepts file names with + @ , = (e.g. `libstdc++.so.6`). The build checks every file name
  beforehand, so no package fails only when it is installed.

## 0.9.3.8

- **Nvidia Vulkan, step two:** Nvidia's Linux libraries first ask whether the driver runs
  (`/sys/module/nvidia/initstate`) and read about the card (`/proc/driver/nvidia/gpus/...`); these exist while an
  Nvidia card runs. `stat` and `access` know the `/proc` and `/sys` files now. Failed requests to the card are logged.
- **Linux Base 2.5:** with the OpenGL/EGL (libglvnd) and Vulkan loaders, which hand a program to its graphics
  card's driver, plus `vulkaninfo` and `vkcube`.
- `/proc/self/comm` for Linux programs.

## 0.9.3.9

- **Terminal: no grey ghost when deleting.** Its see-through background was blended over the old picture instead
  of replacing it, so deleted letters and the old cursor shone through for a moment. New in the SDK: `c_clear`
  starts a window's picture over, also with a see-through colour.

## 0.9.4.0

- **X11 programs (pygame) much smoother:** local connections had 16 KB buffers, so a program sending its whole
  picture to X11 waited hundreds of times per frame. Now 256 KB for local connections (39 MB/s in the emulator)
  and 64 KB for pipes, as on Linux.
- **The mouse no longer disappears over X11 windows** (Xwayland says "no pointer of its own" for every X11 window).
- **Programs can set their own mouse pointer** (SDK: `c_cursor_image`): Colibri shows it over their window's
  content, the usual arrow elsewhere. Linux programs (Wayland and X11) get this by themselves.

## 0.9.5.0

- **Runtimes always included:** Linux Base, Sound, GTK, Python, Firefox, Java 21 and Java 25 come on the stick;
  after setup Colibri puts in what is missing or older by itself (only packages Colibri signed; each runtime
  says so with `"preinstalled": true`). Java 8, Java 17 and X11 are still downloaded when a program needs them.
- **X11 is now only the X server for older programs:** the X11 client libraries and common drawing libraries
  (FreeType, libpng, pixman ...) moved into Linux Base 2.6, so Firefox and GTK no longer need X11. Four
  libraries that were there twice are gone.
- **Firefox sharp and the right size:** Linux programs are told the real screen scale, and Colibri's Wayland
  now has wp_viewporter, which Firefox uses for its page picture.
- **Installer:** the window grows with its content; long texts wrap; the status line no longer sits under the
  buttons. The build refuses package texts that would be cut off.
- **Dock size:** the slider in Settings works now (taken when the mouse lets go).

## 0.9.5.1

- **An administrator without a password could be locked out:** some parts (SSH code, reset, services, drives ...)
  asked for a sudo password that does not exist. Every sudo check in the kernel now asks one rule
  (`process_sudo_now`): the password was typed lately, or there is none to type.
- **One's own password without an administrator:** a user without the sudo right changes their password with
  their old one.
- **SSH pairing:** the code prompt says to use the name of the person signed in at the PC (without naming them).

## 0.9.6.0

- **Sound: pick any output.** Every speaker, headphone, line and HDMI output of every sound chip is found at the
  start; Settings > Sound > "Play on" picks one or "Automatic" (Terminal: `sound outputs`, `sound use NAME|auto`).
- **No 2-minute freeze when changing users:** a changed right or password waited until everything unsaved was on
  the stick, with the PC stopped. It is saved in the background now.
- **No stutter while installing big packages:** the installer reads and writes in 4 MB pieces (the kernel was
  busy for up to 1.7 s at a time, now under 0.2 s).
- **Locking always works**, also without a password (Enter opens it then).
- **The Wi-Fi switch slides** in the top bar too (`c_wifi_power` in the SDK).
- **Screen helpers sleep** when there is nothing to draw instead of holding the cores.
- **Birdwatcher:** a program's own processes (Firefox: one per website) are one row, "Firefox (8)".

## 0.9.6.1

- **No more stalls after start (the root cause):** a program reading a file still on the stick held the kernel
  lock all along -- screen, mouse and emergency console stood still, for seconds with big files. A call now
  reads at most 256 KB and goes on right after the others ran; files from 512 KB on are read piece by piece.
- **Page search 64 times faster** for big requests (it checked millions of pages one by one, lock held).
- **Saving lets readers in** every 50 ms during a long round.
- **Screen helpers** stay up 40 ms after a picture (2 ms was too short).
- **Log:** "Lock: held ..." names the system call and the program.

## 0.9.6.2

- **Firefox with its real icon** (an app can name where its icon comes from: `icon-from.txt`).
- **Setup without the keyboard and mouse check:** that page is gone; checking new keyboards and mice is off by
  default (`sudo devices on` switches it on).

## 0.9.6.3

- **The emergency console is independent:** like the crash screen it owns the PC while open (the other cores stand
  still, the kernel lock and every device lock count as its own), after waiting at most 3 s for stick work to end.
  Esc lets everything go on where it stood.

## 0.9.7.0

- **Onyx 1.2:** built like Settings, every question on a clean card, errors in plain words, progress bars, new
  German texts with nothing sticking out.
- **SDK for all apps:** a large dialog card, an OK card, a progress bar for unknown sizes, a message line,
  shortening long text with "...", greyed-out buttons, toolbar buttons sized to their text; question cards wrap.

## 0.9.7.1

- **Install Colibri fresh on a drive that has it already:** the setup from the stick offers it; only Colibri's own
  part is made new, Windows and every other part stay as they are.

## 0.9.8.0

- **After the setup: the hummingbird's journey.** While Colibri puts in what it brings along (Firefox, Java,
  Python ...), a colourful hummingbird flies on and on through a forest, a desert and a meadow, with a bar that
  shows the real progress. The desktop comes when everything is there, so every app starts at once. For every
  app: `c_journey_frame` in the SDK.
- **Faster start from the stick:** the bundled packages (749 MB) are no longer read into memory at the start.
- **Programs belong to the app that started them,** and a window can be shown for another program
  (`c_window_for`): Firefox's windows count as Firefox in the dock.
- **Firefox uses Colibri's title bar.**
- **Colibri's pointers for every program:** text, hand, cross, move and busy, chosen with `c_cursor_shape`;
  Linux programs get them through `wp_cursor_shape_v1`.
- The Wi-Fi switch in the top bar slides; the lock screen slides in; the password field has a blinking cursor.

## 0.9.8.1

- **Firefox loads faster:** its page cache is in memory (256 MB) instead of on the stick or drive, and it notes
  the open tabs every minute instead of every 15 seconds. Firefox runtime 153.9.0esr-3.

## 0.9.8.2

- **Much faster internet:** a 1 MB receive window per connection with window scaling (it was 64 KB), and segments that
  arrive out of order are kept instead of dropped. Every program gains: Onyx, Firefox, pip.
- **Onyx 1.3:** a step-by-step guide for the Microsoft app ID; the file coming right now is shown under the bar;
  `onyx play` no longer crashes on a new instance.
- After a sudden restart, the log of the start before is kept as `/system/log-before.txt`; the log is saved every
  10 seconds.

## 0.9.8.3

- **Faster WiFi:** the ring between the WiFi driver and the network holds 512 frames instead of 32, the network is
  woken at once, and while data flows Colibri looks every millisecond (it was every 5 ms).

## 0.9.8.4

- **Network:** one ACK for two segments, the rest at the end of each batch (acking every segment overran the WiFi
  card's send queue in the home network).
- **Scrolling:** wheel steps a busy program has not taken yet join into one; several notches in one mouse report are
  all kept.

## 0.9.8.5

- **New runtime Media:** FFmpeg 7.1.5 from Debian (AAC, H.264, H.265, AV1, VP9, MP3, Opus ...), preinstalled.
  Firefox plays YouTube with it (sound and video).
- Starting from an SSD no longer says "stick".

## 0.9.8.6

- **All cores when started from an SSD:** the start program keeps the memory below 1 MB that the other cores wake up
  in before anything else; started from an SSD, Colibri sometimes ran on one core only.

## 0.9.8.7

- **Fixed: big files could stay empty on the drive** when memory was busy (they need no contiguous memory to be
  saved any more).
- **Clipboard for Linux programs:** copy and paste between Firefox and Colibri.
- Nvidia: Vulkan gets past its first request to the card.
- `log-before.txt` really holds the previous start's log.
- CountBird 2.6: no crash when memory runs out.

## 0.9.8.8

- **Fixed: big files could show as empty after a restart** when the firmware failed to read them at start: they are
  read in 4 MB pieces now, and a file that still fails is read later by Colibri itself, never shown as empty.
- WiFi joins faster after switching it on (the card started once instead of twice).
- Networks keep a steady order in menus.
- Nvidia: the control device's event lock.
- Review fixes: no crash when a Vulkan program dies during a GPU request; sound writes bounded; packed downloads
  keep the 48 MB limit and broken ones fail; Onyx deletes an instance only when idle; no Nvidia test pattern or
  5 s wait; helper cores not woken for nothing; Wayland frees copied text.

## 0.9.8.9

- Safer saving: a file is replaced only once its new content is fully saved; names with emoji and other scripts
  are kept; `help`, `history` and `clear` can be redirected in the terminal.
- Fixed: renaming big, not yet read files back and forth (e.g. swapping two over a spare name) could lose a
  file's content. A file moved into /tmp stays readable.
- Saving no longer gets stuck on a move or delete that always fails; a full stick is reported.
- USB audio: speakers and headsets on USB.
- Nvidia: Vulkan programs can register with the driver.
- Packed downloads over the 48 MB limit fail instead of being cut off.

## 0.9.9.0

- Nvidia: Vulkan programs no longer hang setting up the card -- the driver now handles the card's interrupts while
  programs use it, so a program waiting for the card hears back.
- Linux programs find /sys/devices/system/memory/auto_online_blocks.
- Groundwork for glass on the graphics card: a test that runs the frosted glass on the card and compares it.

## 0.9.9.1

- Glass on the graphics card (Nvidia): the new helper `gpu-glass` (started with sudo) draws the frosted glass on the
  card -- the same picture to the pixel, about 1.6 ms for a whole screen on an RTX 5060 instead of 4 ms on all
  8 cores. Without the card, the helper or when the card is slow once, the processor draws it as before.

## 0.9.9.2

- Glass on the graphics card, second try: programs on the other cores now go on running when the kernel lock is
  busy (the glass helper was stopped by its core's clock while the screen's core waited for it). `gpu-glass` is
  in /system/bin now (`sudo gpu-glass`).
- Sound no longer crackles when many sounds play at once: a limiter turns the mix down softly instead of cutting it.

## 0.9.9.3

- Programs read the clock without waiting for the kernel lock (and in ns, no longer in ms).
- gpu-glass takes cores of its own and reports its timing every 5 s.
- Firefox may use the module for protected music and videos (Widevine, fetched by Firefox itself from Google).
- UDP to anything but name lookups is refused at once, so programs fall back to TCP right away.

## 0.9.9.4

- The log says every 10 s which part of the kernel loop took longest (when one took 15 ms or more): the measure
  for taking parts off the big kernel lock.

## 0.9.9.5

- Hang watchdog that works while the kernel lock is stuck: after 30 s without progress the crash screen names the
  culprit, and F8 opens the emergency console (it did not before). Try it: `sudo crash lock`.
- "Reset This PC" ends every other program before it erases anything.
- Texts say "SSD" when Colibri runs from the SSD and "stick" only when it runs from a stick.
- `tools/security_check.py` lists the code from others and checks it at OSV.dev; README updated.

## 0.9.9.6

- The runtimes take Debian 13's security fixes: the package lists are fetched fresh and from trixie-security too,
  the newest version of each package wins (FFmpeg 7.1.6, OpenSSL 3.5.10, Kerberos, D-Bus, zstd: Linux Base 2.7,
  X11, GTK, Media). tools/security_check.py says which Debian 13 fixes are still missing.
