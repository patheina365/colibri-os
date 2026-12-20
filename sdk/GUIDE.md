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
    subtitle.txt  ← optional: what it is, shown with its name (App list, Settings, the Installer),
                    e.g. "Minecraft launcher for Colibri"; translated like other texts (lang/)
    icon.png      ← the icon, optional
    opens.txt     ← optional: file endings this program opens, e.g. "txt md"
    needs.txt     ← optional: runtimes it needs, e.g. "java>=17" (see chapter 9)
    data/         ← optional: pictures and files that go onto the stick too
    cli/          ← optional: Terminal commands of the app, cli/<command>.c each. They are built
                    with the app's other .c files (not myapp.c, the window's) and land in
                    /apps/myapp/bin -- the Terminal finds them by name (c_find_command)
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

**Your app decides how it looks.** `c_theme.dark` and `c_theme.glass` say how
your app looks right now, `c_theme.system_dark` and `c_theme.system_glass`
what the settings say. By default your app follows the settings. You can
choose otherwise, for the whole app or only for one part:

```c
c_look(C_LOOK_LIGHT, C_LOOK_SYSTEM);   /* always light (a drawing program), glass as the settings say */
c_look(C_LOOK_SYSTEM, C_LOOK_OFF);     /* light or dark like the settings, but never glass */
c_look(C_LOOK_SYSTEM, C_LOOK_SYSTEM);  /* follow the settings again (the start value) */

CTheme keep = c_theme;                 /* only one part looks different, e.g. a dark picture area */
c_theme_make(&c_theme, 1, 0);          /* dark, no glass: every control in this part follows */
...draw that part...
c_theme = keep;
```

When someone changes the settings, your window gets `EV_REDRAW` and the theme
is made again, with your choice kept.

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
Title and text wrap on the card; a yes label starting with `!` is greyed out
(e.g. until a name is typed). Something went wrong? `c_tell(&win, &ui, title, text)`
is the same card with only OK.

A bigger card with your own controls on it ("New ...", "Sign in"):

```c
static CSheet sheet;
c_sheet_open(&sheet, &ui);                      /* open it (then ui.focus = your field) */
/* in draw(): */
c_sheet_hide_input(&ui, &sheet);                /* first: nothing behind the card gets clicks */
... the window's controls ...
int a = c_sheet(&win, &ui, &sheet, "New Note", 0, 560, 44, ok ? "Make" : "!Make", 0, &rx, &ry, &rw);
c_textfield(&win, &ui, 1, rx, ry, rw, name, sizeof(name), "Name");   /* on the card */
if (a == 1) { make(); sheet.open = 0; }         /* Cancel and Esc close it by themselves */
```

While something loads: `c_progress(&win, x, y, w, done, total)` (total 0 = not
known: a stripe runs along). A message in the page ("Sodium installed"):
`c_notice(&win, x, y, w, C_NOTICE_GOOD, text)` returns its height. A name that may be
too long for its row: `c_text_fit(&win, x, y, w, name, C_FONT_NORMAL, color)` cuts it
with "...". In a toolbar, `c_toolbar_button(&win, &ui, &right, 0, "Save", 1)` makes the
button as wide as its translated label.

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
`c_utf8_decode` / `c_utf8_encode` read and write one letter; `c_char_lower` makes a big letter small (also Ä, Greek, Cyrillic: for searching).

### Your app in other languages

Colibri speaks English and German (Setup asks first; the command `language de` changes it).
Write every text in English and pass it through `c_tr`:

```c
c_text(&win, 20, 20, c_tr("No files here"), C_FONT_NORMAL, c_theme.text);
snprintf(t, sizeof(t), c_tr(n == 1 ? "%d file" : "%d files"), n);   /* translate the format, not the result */
```

The translations go into `lang/de.txt` in your app's folder (it ends up in `/apps/<name>/lang/de.txt`,
also inside your package): the English line, then the German one after `= `.

```
No files here
= Hier sind keine Dateien
%d files
= %d Dateien
```

A format keeps its placeholders (`%d`, `%s` ...) in the same order: `build.py` checks that.
Buttons, menus, the menu bar, window titles, `c_ask`, sidebars and toolbars translate their labels
themselves; `c_text` does not (it also draws names and what people wrote). Your app's name in the
dock: put `Name` / `= Name auf Deutsch` into your `lang/de.txt` too. When the language changes,
your window gets `EV_REDRAW`: draw again and the texts follow. `tools/lang.py missing yourfile.c`
lists the texts in `c_tr("...")` that have no German yet.

Your app translates itself; the system only tells it which language the person chose:
`c_language()` gives `C_LANG_EN` or `C_LANG_DE`, `c_language_code()` gives `"en"` or `"de"`
(the same as `c_setting(SET_LANGUAGE)`). Ship your own `lang/<code>.txt`, and `c_tr` reads it for you.
An app that has no German yet simply stays in English.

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
    {"General", C_SYM_GEAR, C_RGB(142, 146, 160)},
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
if (c_group_row_lit(&win, &ui, x, gy, w, C_ROW_H, 0) && ui.clicked) ...   /* a row one can click: lit under the pointer */
```

**Symbols.** The system has its own set, drawn with smooth edges and sharp at
every size: `C_SYM_GEAR`, `C_SYM_INFO`, `C_SYM_USERS`, `C_SYM_NETWORK`,
`C_SYM_REMOTE`, `C_SYM_COMPUTER`, `C_SYM_DESKTOP`, `C_SYM_SYSTEM` (a chip),
`C_SYM_BATTERY`, `C_SYM_APPEARANCE`, `C_SYM_GLOBE`, `C_SYM_KEYBOARD`,
`C_SYM_APPS`, `C_SYM_DOCUMENTS`, `C_SYM_FOLDER`, `C_SYM_DOWNLOADS`,
`C_SYM_FONTS`. The sidebar puts them on a coloured tile. Elsewhere you choose
the kind and the colour yourself:

```c
c_draw_icon(&win, x, y, 24, C_SYM_GLOBE, C_ICON_TILE, C_RGB(10, 132, 255));   /* white on a coloured tile */
c_draw_icon(&win, x, y, 24, C_SYM_GLOBE, C_ICON_CIRCLE, colour);              /* white on a coloured circle */
c_draw_icon(&win, x, y, 24, C_SYM_GLOBE, C_ICON_TINT, colour);                /* coloured, on a lightly tinted tile */
c_draw_icon(&win, x, y, 24, C_SYM_GLOBE, C_ICON_DUO, colour);                 /* strong lines, lighter surfaces */
c_draw_icon(&win, x, y, 24, C_SYM_GLOBE, C_ICON_PLAIN, c_theme.text);         /* only the drawing: follows light/dark */
```

`c_draw_symbol` is the tile kind, `c_draw_glyph` the plain one. To see all of
them at once on the Mac: `python3 tests/host/show.py icons x 0 48 icons.png`.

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

Several endings are separated by spaces. `*` means everything that no other program names
(Preview has it). What your program can open, but only when someone asks for it, comes after
`also:`; a whole group is `type:code`, `type:image` ...:

```
txt text log
also: type:code type:markdown
```

Which program opens a file in the end is the person's choice: "Open with ... Always" in Files or
Settings, Default Apps. Your program cannot set this by itself, only ask:
`c_default_app_ask("note", "myapp", 0)` (or `"type:image"` for a whole group). When two apps
name the same ending, the one that was installed first keeps it; the Installer shows what an app
opens before it is installed.

Opening something yourself, like a double click: `c_open_path("/documents/Letter.txt")`.

### What is this file?

```c
const CFileType *t = c_file_type(path);      /* looks at its first bytes and its ending */
if (t) printf("%s\n", t->name);             /* "PNG picture", "Python" ... */
if (t && t->group == C_TYPE_IMAGE) ...       /* C_TYPE_CODE, C_TYPE_PDF, C_TYPE_MODEL ... */
```

For lists, where opening every file would be slow: `c_file_type_name(name)` (only
the ending). The system's file reader knows the kinds (below); a new kind of file is one line in
`reader/types.c`, and every program knows it at once.

### Showing a file inside your window

`c_view` shows almost any file in a rectangle of your window, without your program
knowing the format:

```c
CView *v = c_view_open("/documents/plan.pdf", 0);
for (;;) {
    while (c_event(&e, c_view_wait(v, -1))) c_view_event(v, &e);   /* mouse, wheel, keys */
    c_view_run(v);                                                 /* news from the viewer */
    c_view_draw(v, &win, 0, 52, win.w, win.h - 52);
    c_present_changes(&win);
}
```

`c_view_info(v)` says what it is, how far it is zoomed, which page is shown;
`c_view_do(v, C_VIEW_FIND, 0, "bird")` searches, zooms, turns pages. A broken file can
only end the viewer (a small program of its own), never yours.

A window that shows files and closes again with the space key, like Quick Look on the Mac:
`c_quick_look(&win, files, n, &at)`.

**Your own viewer** for a new kind of file: a program with the functions of `CViewer`
and a file `views.txt` with the types it shows. It needs no change anywhere else:
`docs/PREVIEW.md`. Short example: `viewers/image/image.c`. The word `+folders` in
`views.txt` lets it read the folders below the file too -- everything below it, so ask for it only
when the format really keeps parts in folders (otherwise only the files next to it are readable).

---

## 6. Pictures and fonts

### Pictures

Colibri reads PNG, JPEG, GIF, BMP, ICO and QOI:

```c
int w, h;
uint32_t *px = c_image_load("/apps/myapp/data/picture.png", &w, &h);
if (px) {
    c_image(&win, 20, 20, w / win.scale, h / win.scale, px);
    free(px);    /* when you do not need it any more */
}
```

The pixels are `0xAARRGGBB`. If you already have the picture's bytes in memory
(e.g. from the internet), use `c_image_decode(data, length, &w, &h, &has_alpha)`. Both ask the
system's file reader (below): a broken picture cannot harm your program.

For a picture that is shown in many sizes (zoom), `CPicture` keeps smaller copies of it:
`c_picture_make`, `c_picture_draw`.

### Shapes

`c_fill`, `c_round_rect` and friends are enough for most windows. For real drawing there are
paths: lines and curves with smooth edges, thick and dashed lines, clipping to a shape, colours
that one can see through, pictures turned and squeezed (`c_path_...`, `c_paint_...`, in real
pixels):

```c
CPath p = {0};
CPaint g;
c_path_circle(&p, 100, 100, 60, 40);
c_paint_start(&g, &win);
c_paint_fill(&g, &p, c_matrix_none, 0, c_theme.accent);
c_paint_end(&g);
c_path_free(&p);
```

The letters of a font file (not one of the system's) as paths: `c_outline_open`.

### Files from others: ask the system's file reader

No program reads PDF, Office files, 3D models, archives, pictures ... itself. One program of the system
does: the file reader, `/system/bin/open` (source `reader/`). It runs confined: it may read only the
folder of the file, write nothing, start nothing. A broken or wicked file can at worst end it -- your
program then gets 0 and a reason, and the next question starts a new reader. A fix to a reader is
made once, for every program, also for the apps installed long ago.

```c
CRead *r = c_read_open("/documents/letter.docx", 0);
char why[200], *text = c_read_text(r, &n, why, sizeof(why));      /* Word, Excel, PowerPoint, PDF, EPUB, RTF ... */
char *info = c_read_ask(r, "info", &n, why, sizeof(why));          /* lines "name TAB value" */
char pages[16];
c_read_fact(info, "pages", pages, sizeof(pages));                  /* one of them */
c_read_close(r);
```

The questions (`sdk/include/colibri.h` lists them all): `info`, `text`, `list` (`c_read_list`) and `part N`
(archives), `table` (CSV, TSV: `c_read_table`), `picture W H` (`c_read_picture`: pictures,
drawings, a PDF's first page), `page N SCALE X Y W H` (`c_read_page`), `pagetext N`, `links N`,
`model` (`c_read_model`, then `c_model_draw`), `markdown W ZOOM` (`c_read_markdown`, then
`c_markdown_draw`), `workbook` (an Excel workbook to take over). The same questions are a command
for the Terminal and SSH: `open --info plan.pdf`, `open --text letter.docx`, `open --list photos.zip`,
`open --ask "pagesizes" plan.pdf`.

```c
CRead *r = c_read_open("/documents/part.stl", C_READ_FOLDERS);   /* (also the folders below: a glTF model's pictures) */
CModel *m = c_read_model(r, why, sizeof(why));                     /* STL, OBJ, PLY, glTF, GLB, 3MF */
CModelView v;
c_model_view_fit(m, &v);                    /* all of it, a little from above */
v.turn += 0.5f;                             /* radians; tilt, distance, x, y too */
c_model_draw(m, &v, &win, 0, 52, win.w, win.h - 52, 1);     /* 1: smooth edges (slower) */
```

`c_image_load` and `c_image_decode` (above) and `c_file_type` ask the reader too, by themselves.
To just show a file: `c_view`. Unpacking like a double click in Files, safely (dangerous names,
passwords, room, nothing overwritten, nothing half done):
`c_unpack("/documents/photos.zip", made, sizeof(made), why, sizeof(why), 0, 0)`.

`c_number_read` reads a number out of text without a 0 at its end, `c_base64_decode` and
`c_base64_encode` do base64.

### Long text, a text editor, program code

`c_textview_...` is a ready-made area for long text: scrolling, marking, searching, line
numbers. With `C_TEXT_EDIT` it is a whole editor: cursor, undo, copy and paste, colours, and
`c_textview_load` / `c_textview_save` keep the file's encoding and line ends. The Text Editor
(`apps/texteditor`, 220 lines) is little more than a window around it. The lines come from one text, or one by one from a function of yours (a list
with a million lines costs nothing). `viewers/text/text.c` is a small example.

The search strip at the bottom (Ctrl+F), the same in every program: a `CFindBar finder;`,
`c_find_bar_open(&finder, &ui)`, and in drawing
`c_textview_find_bar(text, &finder, c_find_bar(&win, &ui, &finder, 0, y, w, found, at))`;
F3 is `c_find_step(&finder, 1)`. Before closing a changed file: `c_ask_save(&win, &ui, 0)`; the
title with the file's name and a dot when changed: `c_window_document(&win, path, 0, modified)`.

Program code in colours: `c_code_lang("python")` and `c_code_line` say what every
character of a line is, `c_code_text` draws it. The languages are tables in `lib/code.c`.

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
`myapp.big_text`. Whose a program is comes from its folder (`/apps/myapp/...`), not from its
name: a program somewhere else keeps its settings apart and cannot change an app's. Names with a dot like `system.dark` can be read by everyone,
but changed only with the password.

### Notifications (at the top right, like on a Mac)

```c
c_notify("Saved.");
```

### Sound

Every program's sound is mixed, and there is one volume for everything (Settings, the
speaker at the top, the volume keys). Write 16-bit samples at any rate from 4000 to
192000 a second, 1 or 2 channels (left/right after each other); writing waits while the
stream is full, so you can simply write as you make the sound.

```c
short samples[2 * 4800];                     /* 0.1 s of stereo at 48000 */
int h = c_audio_open(48000, 2);              /* < 0: this PC has no sound */
/* ... fill samples ... */
c_audio_write(h, samples, 4800, 2);
c_audio_close(h);                            /* plays what is left, then frees it */
```

`c_audio_room(h)` says how much fits without waiting (games), `c_audio_waiting(h)` how
much is not heard yet, `c_audio_pause` / `c_audio_stop` pause it or throw the rest away.
A beep: `c_audio_tone(880, 120)`; a little tune: `c_audio_notes` (pairs of Hz and ms).
The volume: `c_audio_volume()`, `c_audio_set_volume(40)`, `c_audio_mute(1)`.
Linux programs play through the same mixer (/dev/snd, the runtime "Linux Sound").

### Light, dark, glass

```c
c_setting(SET_DARK);    /* 1 = dark */
c_setting(SET_GLASS);   /* 1 = glass on */
```

When that changes, your window gets `EV_REDRAW`. With the `c_theme` colours
everything then fits by itself.

### Copy and paste

```c
c_copy_text(text, strlen(text));
char *t = c_paste_text(0);       /* what any program copied last; free() it. 0 = nothing */
```

### Starting other programs

```c
c_spawn_app("texteditor", "/documents/Letter.txt");   /* with a file */
c_spawn_app("calculator", 0);                         /* without */
c_open_path("/documents");                            /* like a double click */
```

**Reading files from strangers?** The code that takes a format apart is the place where a
file made by an attacker can break in. Put it into a small program of its own and start that
with `c_spawn_ex` and the flag `C_SPAWN_CONFINED`: it may read the files in the folder you give it
(`cwd`) and the fonts, compute, and use the pipes it was given -- no writing, no network, no windows, no
other programs, and only as much memory as you say. Big results go through shared memory
(`c_shared_make`, `c_shared_map`). `c_view` works like that: `lib/view.c`.

### The password (sudo)

`c_ask_sudo(&win, &ui, "Change a file of the system?", "...")` shows the whole card with the
password field; draw it last, every frame: 1 = allowed now, 3 = cancelled. Or by hand:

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

### Fetching a web page or a file (HTTP and HTTPS)

`c_fetch` does the whole job: name lookup, connection, encryption (HTTPS),
redirects, packed answers. It goes step by step, so your window stays usable:

```c
CFetch *f = c_fetch_start("https://example.com/list.json");
for (;;) {                                   /* or: once each time round your event loop */
    if (c_fetch_pump(f)) break;              /* 1 = finished */
    c_event(&e, 20);                         /* keep drawing and answering meanwhile */
}
if (c_fetch_ok(f) && c_fetch_status(f) == 200) {
    size_t n;
    char *text = c_fetch_body(f, &n);        /* the whole answer, with a NUL after it */
    ...
} else printf("%s\n", c_fetch_error(f));    /* what went wrong, in plain words */
c_fetch_free(f);
```

- HTTPS checks the site's certificate for real (the roots in `/system/certs/roots.pem`).
  A wrong, expired or unknown certificate fails: there is no "continue anyway".
- `c_fetch_post(url, body, len, "application/json")` sends something;
  `c_fetch_request("PUT", url, "Name: value\r\n", body, len, type)` any method with your own headers.
- `c_fetch_identity("MyApp/1.0", 0, 0)` says who is asking (User-Agent).
- Web addresses: `c_url_parse`, `c_url_resolve` (a link against its page), `c_url_encode_component`.
- Your own protocol over TCP: `c_dns_lookup`, `c_tcp_connect`, `c_tcp_send`, `c_tcp_recv`;
  encrypted with `c_tls_new(socket, host)`, `c_tls_handshake`, `c_tls_send`, `c_tls_recv`.
- `c_ping(ip, 1000)`: the round trip in ms; negative = no answer.

### Reading JSON, checking downloads

Web services answer in JSON. `c_json_parse` reads it into a tree; asking for
something that is not there gives an empty node, so questions can be chained:

```c
char why[120];
CJson *root = c_json_parse(text, len, why, sizeof(why));        /* 0 = broken, why says where */
printf("%s\n", c_json_text(c_json_path(root, "latest.release")));   /* "" when not there */
const CJson *list = c_json_get(root, "versions");
for (int i = 0; i < c_json_count(list); i++)
    printf("%s\n", c_json_text(c_json_get(c_json_at(list, i), "id")));
c_json_free(root);
```

Writing JSON: put it together in a `CBuf`; `c_json_add_text(&buf, text)` adds a text with
quotes and escapes. Checksums: `c_sha1`, `c_sha256`, `c_sha512`, `c_hex`, and
`c_hash_matches(data, len, "a9993e...")` checks a download against the checksum the server named.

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

- goes to `/system/runtimes/<name>`, e.g. `/system/runtimes/java-21`, not to `/apps`
- can be there in several versions side by side: `java-8`, `java-17`, `java-21`, `java-25`
- is not in the app list and not in the dock
- is installed like a program, from a `.colibri` file; the Installer shows "Runtime"

A program says what it needs; it does not need to know folder names:

| Need | Means |
|---|---|
| `java` | any Java |
| `java 8` | Java 8 (the first number of its version is 8) |
| `java>=21` | Java 21 or newer |

Ask while your program runs -- when it is missing, Colibri asks the person whether
to download it (the Installer fetches the signed package, checks it and asks for the
sudo password), and your program waits until that is over:

```c
char id[64], java[200];
if (c_runtime_need("java 17", id, sizeof(id))) {        /* 1 = it is there (now) */
    snprintf(java, sizeof(java), "/system/runtimes/%s/bin/java", id);
    ... start it
}
```

`c_runtime_find` is the same without asking (the newest that fits). In the Terminal:
`runtimes find "java 8"`, `runtimes need "java>=21"`. The command `java` itself is the
newest Java installed.

Or put the need into a file `needs.txt` in the app folder (one per line): then
the Installer installs your program only when it is there ("Needs first: Java 17"),
and a runtime that a program still needs cannot be removed (unless another one
gives the same). Which runtimes Colibri can download is in `/system/runtime-list.txt`
(made by `build.py`).

Runtimes are described in `runtimes/<name>/runtime.json`. `python3 build.py`
packs them into `output/Runtimes/`. Their files come from downloads in
`extern.nosync/`, which are not in Git; a runtime whose download is missing is
skipped.

| Runtime | What | Needs |
|---|---|---|
| `linux` | what every Linux program needs to start | – |
| `java-8`, `java-17`, `java-21`, `java-25` | Java (Temurin, unchanged) | `linux` |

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
