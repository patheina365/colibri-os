# Writing apps for Colibri OS

Everything you need to build your own programs for Colibri. They automatically
look like the programs that come with it.

**Do I have to download the look?** No. The look is built into the system. All
building blocks are in the **SDK**: windows with the glass look, the sidebar,
toolbar and groups of Settings, the office look of PowerBird, the Open and Save
windows, notifications at the top right. If your program uses a building block,
e.g. `c_sidebar(...)`, it looks exactly like Settings. When Colibri's look
changes later, your program changes with it the next time you build it.

| Folder | What is in it |
|---|---|
| `GUIDE.md` | this guide (read it first) |
| `template/myapp/` | a small finished program to copy and build on |
| `include/colibri.h` | **the list of all building blocks**, each with a short explanation |
| `lib/` | the code of the building blocks (you do not need to read it) |
| `abi.h` | numbers for keys, events and settings |

**The quickest way:** copy `sdk/template/myapp` to `apps/myapp`, run
`python3 build.py` in the `ColibriOS` folder, then test it with
`python3 tools/run.py`. "My App" shows up in the dock.

Contents:
1. [Your first program](#1-your-first-program)
2. [Windows](#2-windows)
3. [Buttons and input](#3-buttons-and-input)
4. [The Colibri look](#4-the-colibri-look)
5. [Opening and saving files](#5-opening-and-saving-files)
6. [Pictures and fonts](#6-pictures-and-fonts)
7. [System services](#7-system-services)
8. [Internet and Wi-Fi](#8-internet-and-wi-fi)
9. [Handing it on as a package](#9-handing-it-on-as-a-package-colibri)
10. [Testing](#10-testing)

---

## 1. Your first program

Colibri apps are plain **C programs**. Each one runs on its own, in its own
memory. If one crashes, only that program ends, not the whole PC.

### The folder

```
ColibriOS/apps/
  myapp/          ← folder name = internal name (lowercase, no spaces)
    myapp.c       ← every .c file in the folder gets compiled
    name.txt      ← the name people see, e.g. "My App"
    icon.png      ← the icon, optional
    opens.txt     ← optional: file endings this program opens, e.g. "txt md"
    needs.txt     ← optional: runtimes it needs, e.g. "java" (see chapter 9)
    data/         ← optional: pictures and files that go onto the stick too
```

Without `icon.png` the program gets a coloured icon with its first letter.

### Building

In the `ColibriOS` folder:

```bash
python3 build.py
```

The program ends up in `output/USB-Stick/COLIBRI/APPS/MYAPP/` and shows up in
the dock. Inside Colibri it is `/apps/myapp/MyApp.app`, and its data is under
`/apps/myapp/data/...`.

### The skeleton

Every program has the same three steps:

1. open a window,
2. in a loop: get an event → give it to the controls → draw everything again → present it,
3. stop on `EV_CLOSE`.

```c
#include <stdio.h>
#include <colibri.h>

static CWindow win;
static CUi ui;

static void draw(void) {
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    c_text(&win, 20, 20, "Hello!", C_FONT_LARGE, c_theme.text);
    if (c_button(&win, &ui, 20, 70, 140, 36, "Click me", 1)) {
        c_notify("Clicked!");
    }
}

int main(void) {
    CEvent e;
    if (c_window_open(&win, 500, 360, "My App", WINDOW_TRANSPARENT) < 0) return 1;
    draw(); c_present(&win);
    for (;;) {
        if (c_event(&e, -1)) {           /* -1 = wait until something happens */
            if (e.type == EV_CLOSE) return 0;
            c_ui_event(&ui, &e);
        }
        draw();
        c_ui_end(&ui);
        c_present(&win);
    }
}
```

**Good to know:**
- Buttons and fields are **drawn again on every pass**. They report by
  themselves whether they were clicked ("immediate mode").
- `c_present` shows the finished picture. Nobody ever sees a half-drawn window.
- If something blinks (the cursor in a text field) or moves, do not wait with
  `-1` but e.g. with `c_event(&e, 500)`, and draw again afterwards anyway.

### Plain C works too

`stdio.h` (printf, fopen, fgets ...), `stdlib.h` (malloc, qsort, strtol,
strtod, rand ...), `string.h`, `ctype.h`, `math.h`, `time.h`, `dirent.h`
(reading folders), `unistd.h`, `sys/stat.h`, `setjmp.h`, `inttypes.h`.

`printf` writes into the system log. In the emulator it ends up in
`build.nosync/kernel-log.txt`.

**Not yet:** threads, `fork`/`exec`, sound.

---

## 2. Windows

### Opening a window

```c
c_window_open(&win, 720, 480, "My App", WINDOW_TRANSPARENT | WINDOW_RESIZABLE);
```

- The **size** is in points. On a Retina screen Colibri draws everything twice
  as fine by itself (`win.scale` = 2).
- `WINDOW_TRANSPARENT`: the glass look shows through where you paint
  `c_theme.background`.
- `WINDOW_RESIZABLE`: the window can be made bigger and smaller at **every edge
  and corner**; the green button makes it big.

### Smallest size

```c
c_window_min_size(&win, 520, 320);   /* never smaller than 520 x 320 */
```

Call it right after `c_window_open`. Without it the smallest size is 200 x 120.

### When the size changes

You get `EV_RESIZE` with the new width in `e.x` and the height in `e.y`:

```c
if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
```

Then just draw again as always: `win.w` and `win.h` have the new size.

### Events

| Event | Meaning |
|---|---|
| `EV_KEY` | a key: `e.key` is a character or `K_ENTER`, `K_BACKSPACE`, `K_DELETE`, `K_LEFT/K_RIGHT/K_UP/K_DOWN`, `K_HOME`, `K_END`, `K_PAGE_UP/K_PAGE_DOWN`, `K_ESC`, `K_TAB`, `K_F1` ... `K_F12`; `e.mods` says whether `MOD_SHIFT`, `MOD_CTRL` or `MOD_ALT` are held |
| `EV_KEY_UP` | a key was let go (for games: "held" = between `EV_KEY` and `EV_KEY_UP`) |
| `EV_MOUSE_MOVE`, `EV_MOUSE_DOWN`, `EV_MOUSE_UP` | the mouse, `e.x`/`e.y` inside the window |
| `EV_RIGHT_CLICK` | right mouse button (a context menu) |
| `EV_WHEEL` | the mouse wheel, `e.wheel` is +1 or -1 |
| `EV_RESIZE` | a new size (see above) |
| `EV_MENU` | an item in the menu bar at the top was chosen, `e.x` = its number |
| `EV_DRAG_OVER`, `EV_DROP` | something from another program is carried over / dropped on the window (see `c_drag_get` in `colibri.h`) |
| `EV_REDRAW` | glass or light/dark was switched: draw again |
| `EV_FOCUS` | the window got (`e.x` = 1) or lost (0) the keyboard |
| `EV_CLOSE` | the red button: the program should end |

### More window commands

- `c_window_title(&win, "New title")`
- `c_present(&win)` shows everything, `c_present_rect(&win, x, y, w, h)` only a part (faster)
- `c_present_changes(&win)` shows only what changed since the last time. Much
  faster for big windows, e.g. while typing in a document.
- `c_window_title_color(&win, C_RGB(229, 84, 44))` paints the bar at the top of
  the window in your colour (like office apps); `0` = glass as usual. Office
  apps that use `c_office_init` get their app colour by themselves.
- `c_window_close(&win)`

### Drawing

`c_fill`, `c_round_rect`, `c_round_outline`, `c_circle`, `c_line`,
`c_thick_line`, `c_gradient`, `c_image`, `c_image_scaled`, `c_text`,
`c_text_right`, `c_text_wrap` (text with line breaks), `c_text_width`,
`c_font_height`, `c_clip` (draw only inside an area).

Colours: `C_RGB(r, g, b)` or `C_RGBA(r, g, b, opacity)`, all as `0xAARRGGBB`.
`c_shade(colour, percent)` makes a colour lighter (+) or darker (-),
`c_color_mix(a, b, t)` goes part of the way from `a` to `b` (t = 0 ... 255).

**Use the theme colours where you can.** They follow light/dark and the glass:
`c_theme.background`, `surface`, `surface2`, `text`, `text_dim`, `line`,
`accent`, `accent_text`.

---

## 3. Buttons and input

You draw all controls again on every pass. They return `1` when something happened.

```c
if (c_button(&win, &ui, x, y, 140, 32, "Save", 1)) save();              /* 1 = the coloured button */
if (c_switch(&win, &ui, x, y, &on)) ...                                  /* a switch like on a phone */
if (c_textfield(&win, &ui, 1, x, y, 300, text, sizeof(text), "Name")) ... /* 1 = Enter was pressed */
c_password_field(&win, &ui, 2, x, y, 300, pw, sizeof(pw), "Password");   /* shows only dots */
if (c_ui_hover(&ui, x, y, w, h)) ...                                     /* is the mouse over it? */
```

Every text field needs its own number: 1, 2, 3 ...

A question on a card in the middle of the window ("Delete ...?"):
`c_ask(&win, &ui, title, text, "Delete", 0)`; draw it last, every frame while it
is asked. It returns 1 = yes, 2 = no, 3 = Cancel, 0 = nothing yet.

### The menu bar at the top (like on a Mac)

Set it once after opening the window:

```c
static const CMenuItem menu[] = {
    {"File", "Open...", "Ctrl+O", 1},
    {"File", "-", "", 0},                 /* "-" = a line */
    {"File", "Save", "Ctrl+S", 2},
    {"Edit", "Undo", "Ctrl+Z", 3},
};
c_menu_set(&win, menu, 4);
```

When someone picks an item, `EV_MENU` comes with `e.x` = its number. The keys
(e.g. `Ctrl+S`) are only shown in the menu; catch them yourself in `EV_KEY`.

### Right-click menu

```c
static CMenu cm;
/* in draw(): */
c_menu_hide_input(&ui, &cm);                    /* at the very start */
... your controls ...
if (ui.right_clicked) c_menu_open(&cm, &ui);
static const char *const items[] = {"Copy", "Paste", "-", "!Delete"};   /* "!" = grey */
int i = c_menu(&win, &ui, &cm, items, 4);       /* at the very end; i = the chosen item or -1 */
```

### Text with umlauts and other letters

Text is UTF-8: one letter can be several bytes. To move a cursor one letter
(not one byte), use `c_utf8_next(text, length, i)` and `c_utf8_prev(text, i)`;
`c_utf8_count(text, length)` counts the letters (length -1 = up to the 0).
`c_utf8_decode` / `c_utf8_encode` read and write one letter.

---

## 4. The Colibri look

So that all programs fit together, there are ready-made building blocks. All
spacing follows an 8-point grid (`C_SPACE` = 8). There are two kinds of look.

### A) Normal programs (like Settings)

```
+-----------+-----------------------------------+
| sidebar   | toolbar: title          [buttons] |
|           |-----------------------------------|
|  item     | content: groups with rows         |
|  item     |                                   |
+-----------+-----------------------------------+
```

```c
static const CSidebarItem items[] = {
    {"General", C_SYM_INFO, C_RGB(142, 146, 160)},
    {"Files",   C_SYM_FOLDER, C_RGB(10, 132, 255)},
};
int k = c_sidebar(&win, &ui, 0, items, 2, chosen);      /* the clicked item or -1 */
if (k >= 0) chosen = k;

int y = c_toolbar(&win, C_SIDEBAR_W, items[chosen].label) + 20;   /* where the content starts */
int right = win.w;
if (c_toolbar_button(&win, &ui, &right, 80, "Save", 1)) ...        /* buttons from right to left */

int x = C_SIDEBAR_W + 24, w = win.w - C_SIDEBAR_W - 48;
int gy = c_group(&win, x, y, w, "MY GROUP", 2);                     /* a card with 2 rows */
c_group_row(&win, x, gy, w, 0, "Version", "1.0");
c_group_row(&win, x, gy + C_ROW_H, w, 1, "Dark", 0);               /* 0 = room for a switch */
```

Sidebar symbols: `C_SYM_INFO`, `C_SYM_APPEARANCE`, `C_SYM_APPS`,
`C_SYM_KEYBOARD`, `C_SYM_FOLDER`, `C_SYM_DESKTOP`, `C_SYM_DOCUMENTS`,
`C_SYM_SYSTEM`, `C_SYM_COMPUTER`, `C_SYM_FONTS`, `C_SYM_DOWNLOADS`.

**To copy from:** `template/myapp/myapp.c` and `apps/settings/settings.c`.

### B) Office programs (like PowerBird, PageBird, CountBird)

For programs that edit a document there is the office look:

```
[File] Home  Insert  Design ...            [↶][↷][💾] [▶ Present]    tabs
[big   ] [small]  |  [Font   v][24 v]  |  ...                          ribbon
[button] [small]  |  [B][U][Colour v]  |
       Clipboard  |        Font        |                               group names
+--------+-------------------------------------------------------------+
| pages  | your document                                               |
+--------+-------------------------------------------------------------+
Page 1 of 3                    Saved                             70 %   status bar
```

| Building block | What for |
|---|---|
| `c_office_init(&of, &win, &ui, colour)` | once at the start; `colour` is your program's colour |
| `c_office_tabs(&of, names, n, &tab)` | the tabs at the top; returns 1 when "File" was clicked |
| `c_office_primary`, `c_office_quick` | the buttons at the top right (Present, Undo, Save) |
| `c_office_button`, `c_office_dropdown`, `c_office_color_button` | buttons in the ribbon |
| `c_office_group(&of, x0, x1, "Name")` | ends a group in the ribbon |
| `c_office_popup_*`, `c_office_menu_item` | drop-down menus |
| `c_office_pages` | the small page pictures on the left |
| `c_office_status` | the status bar at the bottom |
| `c_office_ask` | a question in the middle ("Save the changes?") |
| `c_office_start` | the start screen with templates and the recent files |
| `c_office_recent_remember`, `c_office_recent_load` | the recent files (kept in your settings) |
| `c_office_title(&of, path, modified)` | the window title: the file name, with " •" when not saved |
| `c_office_banner` | the coloured band with the hummingbird, e.g. for a welcome page |

A whole example is in `include/colibri.h` in the section "Office apps".

**Tips from PowerBird:**
- The document comes first. Bars stay flat, and what is rarely needed is folded away.
- Always open the Open and Save windows **after** drawing (see the template).

---

## 5. Opening and saving files

### The system windows (like on a Mac)

Every program uses the same two windows. That is two commands:

```c
char path[256];
if (c_open_dialog(&win, "Open", "txt md", path, sizeof(path))) load(path);
if (c_save_dialog(&win, "Save", "Note.txt", path, sizeof(path))) save(path);
```

- `"txt md"`: the file endings that can be opened; `0` = all.
- `"Note.txt"`: the suggested name, or a whole path like `"/documents/Note.txt"`.
- Returns `1` = chosen (the whole path is in `path`), `0` = cancelled.
- If the file is there already, the Save window asks by itself whether to replace it.
- The windows remember the last folder used.

**Important:** these windows wait until the user is done. So open them **after**
`c_present`, not in the middle of drawing: in the click only remember "wants to
save", and open the window afterwards. The template does it that way.

### Reading and writing

Reading is plain C (`fopen`, `fread`, `fgets` ...). For **saving a document**
use the SDK, so that a crash or a full stick never destroys the old file:

```c
c_save_file(path, data, length);        /* 0 = saved */
```

It makes the folders, writes `<path>.tmp` and then puts it in place of the file
in one step. If you write piece by piece:

```c
FILE *f = c_save_begin(path);           /* 0 = could not */
fprintf(f, "Hello\n");
if (c_save_end(f, path) < 0) c_notify("Could not save. The old file is unchanged.");
```

Reading folders: `opendir`/`readdir` from `dirent.h`. Deleting a whole folder:
`c_remove_all(path)`. The name of a file without its folder: `c_path_name(path)`.

### The folders

| Folder | What is in it |
|---|---|
| `/documents/` | your documents |
| `/desktop/` | the desktop |
| `/downloads/` | downloads from the browser and from `curl` |
| `/apps/name/` | the programs and their data |
| `/system/` | settings (changing them needs the password) |

### Being opened with a double click

Write the endings into `apps/myapp/opens.txt`, e.g. `note`. When someone double
clicks a `.note` file, your program starts and gets the file as `argv[1]`:

```c
int main(int argc, char **argv) {
    ...
    if (argc > 1) load(argv[1]);
```

Opening something yourself, like a double click: `c_open_path("/documents/Letter.txt")`.

---

## 6. Pictures and fonts

### Pictures

Colibri reads PNG, JPEG, GIF and BMP:

```c
int w, h;
uint32_t *px = c_image_load("/apps/myapp/data/picture.png", &w, &h);
if (px) {
    c_image(&win, 20, 20, w / win.scale, h / win.scale, px);
    free(px);    /* when you do not need it any more */
}
```

The pixels are `0xAARRGGBB`. If you already have the picture's bytes in memory
(e.g. from the internet), use `c_image_decode(data, length, &w, &h, &has_alpha)`.

### Fonts

Ready to use:

| Name | Font |
|---|---|
| `C_FONT_NORMAL` | Inter 15 |
| `C_FONT_BOLD` | Inter SemiBold 15 |
| `C_FONT_LARGE` | Inter Display 24 |
| `C_FONT_TITLE` | Inter Display Bold 46 |
| `C_FONT_MONO` | JetBrains Mono 14 (all letters the same width) |

Any other font from `/system/fonts`, in any size:

```c
int f = c_font("Nunito-Bold", 20);      /* -1 = not there */
c_text(&win, 20, 20, "Hello", f, c_theme.text);
```

Umlauts work, text is UTF-8. Hummingbird characters: `C_CHAR_BIRD`, `C_CHAR_FLOWER`.

---

## 7. System services

### Remembering settings (they survive a restart)

```c
c_pref_set_int("big_text", C_PREF_BOOL, 1);      /* save */
int big = (int)c_pref_int("big_text", 0);        /* read; 0 = if there is nothing yet */
c_pref_set_text("last_file", "/documents/a.txt");
char t[256]; c_pref_text("last_file", t, sizeof(t));
```

A name without a dot belongs to your program; it is stored as
`myapp.big_text`. Names with a dot like `system.dark` can be read by everyone,
but changed only with the password.

### Notifications (at the top right, like on a Mac)

```c
c_notify("Saved.");
```

### Light, dark, glass

```c
c_setting(SET_DARK);    /* 1 = dark */
c_setting(SET_GLASS);   /* 1 = glass on */
```

When that changes, your window gets `EV_REDRAW`. With the `c_theme` colours
everything then fits by itself.

### Starting other programs

```c
c_spawn_app("texteditor", "/documents/Letter.txt");   /* with a file */
c_spawn_app("calculator", 0);                         /* without */
c_open_path("/documents");                            /* like a double click */
```

### The password (sudo)

Some things need the password, e.g. switching off or changing system files:

```c
if (c_sudo(password, 0) == 0) c_power_off();   /* 0 = right; it counts for 5 minutes */
```

### Time and date

Plain C (`#include <time.h>`):

```c
time_t now = time(0);
struct tm *t = localtime(&now);
printf("It is %02d:%02d on %d.%d.%d\n", t->tm_hour, t->tm_min, t->tm_mday, t->tm_mon + 1, t->tm_year + 1900);

char text[64];
strftime(text, sizeof(text), "%A, %d %B %Y  %H:%M", t);   /* "Friday, 11 December 2026  23:15" */
```

`strftime` knows `%Y %m %d %H %M %S` and the names `%A %a` (weekday) and
`%B %b` (month). For date maths use `mktime` (a date -> seconds since 1970) and
`gmtime` (seconds -> a date); the PC clock already runs on local time.

**For stopwatches and animations** use `c_millis()` instead: milliseconds since
the start. It never jumps back, not even when someone sets the clock. A clock
that moves needs `c_event(&e, 1000)`, so your program draws again every second.
For smooth movement, `c_ease(t)` turns 0 ... 1 into a soft start and stop.

### Random numbers

`rand()` is fine for games. For anything secret (keys, passwords, TLS) use
`c_random_bytes(buffer, n)`: it comes from the kernel's random source.

### More

- `c_sysinfo(&info)`: processor, memory, screen
- `c_processes(list, max)`, `c_kill(pid)`: running programs
- `c_hardware(list, max)`: every device in the PC, its maker and its driver
- `c_size_text(out, max, bytes)`: "1.4 MB"
- `c_crc32(data, n)`: the zip/PNG checksum
- `c_term_new`, `c_term_start`, `c_term_run`, `c_term_event`, `c_term_draw`: a terminal in your
  window, with a program in it (`apps/ssh/ssh.c` is a small example)
- `c_ssh_hosts(list, max)`: the computers saved for `ssh`; `c_ssh_me(out, max)`: how others reach this PC
- `c_capture_ask(what)`, `c_capture_frame(...)`: a picture of the screen, and what changed since the
  last one. The person is asked every time (`apps/capture/capture.c` uses the same functions)
- `c_video_new`, `c_video_frame`: pictures to H.264; `c_movie_new`, `c_movie_add`, `c_movie_end`: an `.mp4`
- `c_image_save(path, pixels, w, h)`: a PNG; `c_deflate_zlib(...)`: packs data

---

## 8. Internet and Wi-Fi

### Connected?

```c
CNetInfo n;
c_net_info(&n);
if (n.state == 3) printf("Address %s\n", c_ip_text(n.ip));   /* 3 = connected */
```

### Fetching a web page or a file (HTTP)

```c
unsigned ip;
if (c_dns_lookup("example.com", &ip, 3000) == 0) {
    int h = c_tcp_connect(ip, 80, 5000);
    if (h >= 0) {
        const char *ask = "GET / HTTP/1.0\r\nHost: example.com\r\n\r\n";
        c_tcp_send(h, ask, strlen(ask));
        char buf[4096]; int n;
        while ((n = c_tcp_recv(h, buf, sizeof(buf), 5000)) > 0) { /* use buf */ }
        c_tcp_close(h);
    }
}
```

- `c_ping(ip, 1000)`: the round trip in ms; negative = no answer
- HTTPS (encrypted) is only done by the browser itself for now.

### Wi-Fi

```c
char text[4096];
c_wifi(0, text, sizeof(text));   /* the state as text */
c_wifi(1, text, sizeof(text));   /* switch the card on and look for networks */
c_wifi(2, text, sizeof(text));   /* the networks found */
c_wifi(3, "MyWifi\npassword", ...);   /* join */
c_wifi(4, text, sizeof(text));   /* leave */
```

In the Terminal it is easier: `wifi scan`, then `wifi connect Name`. Wi-Fi
works with Intel cards so far (AX200/AX210/AX201 ...).

---

## 9. Handing it on as a package (.colibri)

Your program can be handed on as **one file**. Double click it and the
Installer installs it. That is how PowerBird, PageBird and CountBird come to you.

Put a file `package.json` into your app folder:

```json
{
  "name": "My App",
  "version": "1.0",
  "author": "Your name",
  "description": "What my program does, in one sentence."
}
```

Then `python3 build.py`. Instead of going into the dock, your program now comes
as `output/USB-Stick/COLIBRI/DESKTOP/MYAPP.COLIBRI` onto the desktop.

The file holds the name, version, author and description that the Installer
shows, all files of the program (program, icon, `data/`), and a checksum: if
the file is broken, e.g. after a download that stopped, the Installer does not
install it.

You can put the file anywhere: on the stick, a web page, a server at home.
Click the link in the Colibri browser; the file lands in `/downloads`. Double
click it there and install it.

### Runtimes: Java and the like

Some programs need something that is not a program itself, e.g. Java. Colibri
calls that a **runtime**. A runtime:

- goes to `/system/runtimes/<name>`, e.g. `/system/runtimes/java`, not to `/apps`
- is not in the app list and not in the dock
- is installed like a program, from a `.colibri` file; the Installer shows "Runtime"

If your program needs a runtime, put a file `needs.txt` into the app folder
(one runtime per line):

```
java
```

If the runtime is missing, the Installer says "Needs first: Java" and installs
your program only when it is there. A runtime that a program still needs
cannot be removed. Which version is installed: `c_runtime_version("java", out, max)`.

Runtimes are described in `runtimes/<name>/runtime.json`. `python3 build.py`
packs them into `output/Runtimes/`. Their files come from downloads in
`extern.nosync/`, which are not in Git; a runtime whose download is missing is
skipped.

| Runtime | What | Needs |
|---|---|---|
| `linux` | what every Linux program needs to start | – |
| `java` | Java 21 (Temurin, unchanged) | `linux` |

---

## 10. Testing

```bash
python3 tools/run.py
```

This starts Colibri in the emulator (QEMU) on the Mac, with a window. To run it
without a window, following a script and taking screenshots:

```bash
python3 tools/run.py script.txt
```

The script has one step per line, `milliseconds command ...`:

```
3000 shot /tmp/a.png        save a screenshot
3500 type Hello             type text
3600 key f9                 press a key (QEMU key name)
3700 mouse 40 -20           move the mouse (relative, small steps)
3800 click                  left click
9000 end
```

A program starts by itself when its path (e.g. `/apps/myapp/MyApp.app`) is
listed in `system/autostart.txt`. A program that comes as a package is
installed in `/apps` for testing when you build with `COLIBRI_PREINSTALL=1`.
