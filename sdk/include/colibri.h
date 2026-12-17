/* Colibri OS -- everything a program needs for windows and controls.
   See sdk/GUIDE.md. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "../abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- Raw system call ------------------------------------------------------ */
long c_syscall(long nr, long a, long b, long c, long d, long e);

/* --- Colours: 0xAARRGGBB (AA = opacity, FF = solid) ----------------------- */
typedef uint32_t CColor;
#define C_RGB(r, g, b) (0xFF000000u | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
#define C_RGBA(r, g, b, a) (((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
/* Traffic lights: good, warning, bad (the system colours, like on the Mac) */
#define C_COLOR_GOOD C_RGB(52, 199, 89)
#define C_COLOR_WARN C_RGB(255, 159, 10)
#define C_COLOR_BAD  C_RGB(255, 69, 58)
#define C_COLOR_LEVEL(pct) ((pct) >= 85 ? C_COLOR_BAD : (pct) >= 60 ? C_COLOR_WARN : C_COLOR_GOOD)   /* a load in percent */

/* --- Fonts ------------------------------------------------------------------
   Real TrueType fonts from /system/fonts, in any size, for every program.
   The standard ones are ready to use; any other: c_font("Name", size). */
#define C_FONT_NORMAL 0         /* Inter 15 */
#define C_FONT_BOLD   1         /* Inter SemiBold 15 */
#define C_FONT_LARGE  2         /* Inter Display SemiBold 24 */
#define C_FONT_TITLE  3         /* Inter Display Bold 46 */
#define C_FONT_MONO   4         /* JetBrains Mono 14, fixed width */
/* A font from /system/fonts by file name without ".ttf" (e.g. "Nunito-Bold",
   "SourceSerif4-Regular", "Colibri"), size in points. Returns the number to
   give to c_text, or -1 if there is no such font. Same name + size = same number. */
int c_font(const char *name, int size);
/* The font's own full name, e.g. "Source Serif 4 Bold"; returns its length */
int c_font_name(int font, char *out, int max);
/* Names of all fonts in /system/fonts (sorted); returns how many */
int c_font_list(char names[][48], int max);
/* Special characters of the Colibri font */
#define C_CHAR_BIRD      "\xEE\x80\x80"     /* U+E000 hummingbird */
#define C_CHAR_DEAD_BIRD "\xEE\x80\x81"     /* U+E001 dead hummingbird */
#define C_CHAR_FLOWER    "\xEE\x80\x82"     /* U+E002 flower */

/* --- Windows ---------------------------------------------------------------- */
/* Sizes and positions are in POINTS. On a Retina screen (scale 2) one point
   is 2 x 2 real pixels: the SDK draws everything twice as fine by itself,
   programs do not have to care. Only whoever writes into "pixels" directly
   (or passes images to c_image) works with real pixels: pw x ph. */
typedef struct {
    int id;                     /* id at the kernel */
    int w, h;                   /* size of the content in points */
    uint32_t *pixels;           /* pw * ph real pixels, row by row (drawn unseen) */
    uint32_t *shown;            /* what the screen shows; c_present copies pixels there */
    int flags;
    /* drawing only inside this rectangle (in real pixels, see c_clip) */
    int cx0, cy0, cx1, cy1;
    int scale;                  /* 1, or 2 on Retina screens */
    int pw, ph;                 /* real pixels: w * scale, h * scale */
} CWindow;

/* flags: 0, WINDOW_RESIZABLE, WINDOW_TRANSPARENT (or both) */
int c_window_open(CWindow *win, int width, int height, const char *title, int flags);
void c_window_title(CWindow *win, const char *title);
void c_window_min_size(CWindow *win, int width, int height);   /* the user cannot make it smaller (content size; 0, 0 = the usual 200 x 120) */
void c_window_title_color(CWindow *win, CColor color);    /* title bar in your colour (0 = glass as usual) */
int c_window_resize(CWindow *win, int width, int height);  /* call after EV_RESIZE */
void c_window_close(CWindow *win);
/* Drawing happens out of sight; only c_present puts the finished picture on
   the screen -- so nobody ever sees a half-drawn window. */
void c_present(CWindow *win);                               /* show the whole window again */
void c_present_rect(CWindow *win, int x, int y, int w, int h);
void c_present_changes(CWindow *win);                       /* only what changed: fast for big windows */

/* Get an event. timeout_ms: 0 = don't wait, -1 = wait until one arrives.
   Returns 1 = event, 0 = none. */
int c_event(CEvent *e, int timeout_ms);

/* --- Drawing into the window ------------------------------------------------ */
void c_clip(CWindow *win, int x, int y, int w, int h);      /* w or h = 0: whole window */
/* Filling the WHOLE window replaces its pixels (start of a new frame);
   smaller fills blend on top. */
void c_fill(CWindow *win, int x, int y, int w, int h, CColor color);
void c_round_rect(CWindow *win, int x, int y, int w, int h, int radius, CColor color);
void c_round_outline(CWindow *win, int x, int y, int w, int h, int radius, CColor color);
void c_circle(CWindow *win, int cx, int cy, int radius, CColor color);
void c_line(CWindow *win, int x0, int y0, int x1, int y1, CColor color);
void c_gradient(CWindow *win, int x, int y, int w, int h, CColor top, CColor bottom);
void c_image(CWindow *win, int x, int y, int w, int h, const uint32_t *pixels);   /* with alpha; pixels: (w*scale) x (h*scale) */
int c_text(CWindow *win, int x, int y, const char *text, int font, CColor color);  /* returns width */
int c_text_width(const char *text, int font);
int c_text_right(CWindow *win, int right, int y, const char *text, int font, CColor color);  /* ends at x = right */
int c_font_height(int font);
/* Text that wraps at width w. Returns the height used */
int c_text_wrap(CWindow *win, int x, int y, int w, const char *text, int font, CColor color);

/* Small helpers that many apps need */
void c_size_text(char *out, int max, unsigned long long bytes);  /* "512 bytes", "1.5 KB", "12.3 MB", "2.0 GB" */
float c_ease(float t);                        /* animations: 0..1 -> 0..1, slow at both ends (outside 0..1: clamped) */

/* --- Theme (follows glass and light/dark from the settings) ----------------- */
typedef struct {
    CColor background;          /* window background (transparent with glass) */
    CColor surface;             /* cards, fields */
    CColor surface2;            /* a bit stronger: buttons */
    CColor text, text_dim;
    CColor line;
    CColor accent, accent_text;
    int glass, dark;
} CTheme;
extern CTheme c_theme;
void c_theme_load(void);        /* c_event calls it on EV_REDRAW, c_window_open too */

/* --- Controls (immediate mode: draw everything again each frame) ------------ */
typedef struct {
    int mx, my;                 /* mouse inside the window */
    int down;                   /* left button held right now */
    int clicked;                /* released during this frame */
    int press_x, press_y;       /* where the button went down */
    int key, mods;              /* key typed during this frame (0 = none); mods: MOD_... held right now */
    int wheel;
    int focus;                  /* which text field is typing (its id) */
    int right_clicked;          /* right button pressed during this frame ... */
    int right_x, right_y;       /* ... here */
} CUi;

/* Give an event to the controls; then draw, then c_ui_end */
void c_ui_event(CUi *ui, const CEvent *e);
void c_ui_end(CUi *ui);
int c_ui_hover(CUi *ui, int x, int y, int w, int h);        /* mouse over the rectangle? */

/* style: 0 = normal, 1 = accent colour. Returns 1 = clicked */
int c_button(CWindow *win, CUi *ui, int x, int y, int w, int h, const char *text, int style);
/* iOS-style switch. Returns 1 = toggled */
int c_switch(CWindow *win, CUi *ui, int x, int y, int *value);
/* A slider w points wide: drag or click the line; *value from lo to hi. Returns 1 = changed */
int c_slider(CWindow *win, CUi *ui, int x, int y, int w, int *value, int lo, int hi);
/* One-line text field. id = your own number > 0. Returns 1 = Enter */
int c_textfield(CWindow *win, CUi *ui, int id, int x, int y, int w, char *text, int max, const char *placeholder);
/* The same for passwords: shows only dots */
int c_password_field(CWindow *win, CUi *ui, int id, int x, int y, int w, char *text, int max, const char *placeholder);

/* Context menu (right click). Use it like this:
     static CMenu menu;
     draw(): c_menu_hide_input(&ui, &menu);         first: controls behind an open menu get no clicks
             ... all your controls, using ui.right_clicked to call c_menu_open(&menu, &ui) ...
             i = c_menu(&win, &ui, &menu, items, n);  last: draws it, i = chosen item or -1
   Items: text; "-" = a line; text starting with "!" = greyed out.
   The menu closes on a choice, a click outside it or Esc. */
typedef struct {
    int open, x, y;
    int hidden;                 /* c_menu_hide_input took the input away this frame */
    CUi saved;                  /* the real input while the menu is open */
} CMenu;
void c_menu_open(CMenu *m, CUi *ui);
void c_menu_hide_input(CUi *ui, CMenu *m);
int c_menu(CWindow *win, CUi *ui, CMenu *m, const char *const *items, int n);

/* A question on a card in the middle of the window (the rest darkened), e.g. "Delete ...?".
   Draw it last, every frame while it is asked. Returns 1 = yes (accent button, right),
   2 = no (next to it; no = 0: none), 3 = Cancel (left, or Esc), 0 = nothing yet.
   text may be 0. c_ask_room leaves room (points high) below the text for your own
   controls (a password field ...): they go at *rx, *ry, at most *rw wide. */
int c_ask(CWindow *win, CUi *ui, const char *title, const char *text, const char *yes, const char *no);
int c_ask_room(CWindow *win, CUi *ui, const char *title, const char *text, const char *yes, const char *no,
               int room, int *rx, int *ry, int *rw);

/* --- System ------------------------------------------------------------------ */
int c_spawn(const char *path);
/* Start a program with a file: it gets the file as argv[1] */
int c_spawn_with(const char *path, const char *file);
int c_setting(int nr);
void c_setting_set(int nr, int value);
int c_sysinfo(CSysInfo *info);
int c_processes(CProcess *list, int max);
int c_kill(int pid);
uint64_t c_millis(void);        /* since boot */

/* --- Shell (desktop and taskbar) ---------------------------------------------- */
void c_window_move(CWindow *win, int x, int y);             /* WINDOW_PANEL and WINDOW_OVERLAY only */
int c_windows(CWindowInfo *list, int max);                  /* all normal windows */
int c_window_action(int id, int action);                    /* WA_ACTIVATE / WA_MINIMIZE / WA_CLOSE */
void c_reboot(void);
int c_lock(void);               /* show the lock screen; <0 = no password set yet */
typedef struct { uint16_t vendor, device; int wireless; } CNetCard;
int c_net_cards(CNetCard *list, int max);   /* network cards in the PC (no driver yet) */
/* The menu bar at the top (like on the Mac): an app lists its menus once;
   a chosen item arrives as EV_MENU with e.x = its id. item "-" = a line.
   Example: {"File", "Save", "Ctrl+S", 2}  */
typedef struct { const char *menu, *item, *keys; int id; } CMenuItem;
int c_menu_set(CWindow *win, const CMenuItem *items, int count);
int c_menu_get(int window_id, char *text, int max);       /* (taskbar) */
int c_menu_pick(int window_id, int item);                 /* (taskbar) */

/* --- Open and Save: the same system windows in every app (like on the Mac) ----
   They wait until the user is done; while open, your window gets no input.
   types: file endings that can be opened, e.g. "txt md" (0 or "" = all files).
   suggested: a name ("Notes.txt") or a whole path ("/documents/Notes.txt").
   1 = chosen (out has the full path), 0 = cancelled. Save asks before replacing a file. */
int c_open_dialog(CWindow *parent, const char *title, const char *types, char *out, int max);
int c_save_dialog(CWindow *parent, const char *title, const char *suggested, char *out, int max);

/* --- Pictures (PNG, JPEG, GIF, BMP) and unpacking (DEFLATE) --------------
   Pixels are 0xAARRGGBB, w * h of them, from malloc: free() them. 0 = cannot read. */
uint32_t *c_image_load(const char *path, int *w, int *h);
uint32_t *c_image_decode(const unsigned char *data, size_t len, int *w, int *h, int *has_alpha);
unsigned char *c_inflate_raw(const unsigned char *in, size_t len, size_t *out_len);    /* malloc'd, 0 = broken */
unsigned char *c_inflate_zlib(const unsigned char *in, size_t len, size_t *out_len);
unsigned char *c_inflate_gzip(const unsigned char *in, size_t len, size_t *out_len);
unsigned char *c_deflate_zlib(const unsigned char *in, size_t len, size_t *out_len);    /* packs (for PNG, zip ...); malloc'd */
uint32_t c_crc32(const void *data, size_t len);     /* the zip/PNG checksum (fast, with a table) */

int c_image_save(const char *path, const uint32_t *pixels, int w, int h);   /* as PNG (without alpha). 0 = ok */

/* --- Seeing the screen: screenshots, recording, streaming ------------------------------
   Every program may ask. The person decides and picks the part (the system's own question);
   the menu bar shows it until you end it, and they can end it there any time.
     int h = c_capture_ask("Streams the screen to your Mac");      (< 0: not possible now)
     in your loop: CCapture c;
       if (c_capture_state(h, &c) == C_CAPTURE_ASKING) ... wait;   REFUSED or ENDED: stop
       ON: pixels = malloc(c.w * c.h * 4), then for every picture
           n = c_capture_frame(h, &c, pixels, 0);   parts that changed (0 = nothing new), c.changed[]
     c_capture_end(h);
   The size stays the same from ON to the end. all = 1 writes the whole picture
   (the first time anyway). Give it the same pixels every time: it compares with them. */
int c_capture_ask(const char *what);
int c_capture_state(int h, CCapture *c);                                      /* -> C_CAPTURE_... */
int c_capture_frame(int h, CCapture *c, uint32_t *pixels, int all);           /* -> changed parts, < 0 = it has ended */
void c_capture_end(int h);
CRect c_capture_mouse(const CCapture *c, uint32_t *pixels);                   /* draws the pointer into a picture (into a copy!); -> where */
int c_captures(CCaptureUse list[C_CAPTURES]);                                 /* who sees the screen now, or asks for it -> how many */

/* --- Video: pictures to H.264 (every browser, phone and computer plays it) ----------------
   Made for screens: what did not change costs nothing. One picture at a time, in order. */
typedef struct CVideo CVideo;
CVideo *c_video_new(int w, int h, int quality);         /* even sizes up to 4096 x 4096; quality 1..100 (75 is good) */
/* One picture (w * h pixels). changed: the parts that are new (n = 0: look everywhere). key = 1: it can be
   shown without the ones before (always so for the first). -> bytes, *data is valid until the next call;
   Annex B ("00 00 00 01" units, a key picture begins with SPS and PPS) */
int c_video_frame(CVideo *v, const uint32_t *pixels, const CRect *changed, int n, int key, const uint8_t **data);
void c_video_quality(CVideo *v, int quality);           /* from the next picture on (a slow line: less) */
/* Nothing new on the screen, but time: what was written in a lower quality than now is made better, about
   "most" bytes of it at once. Call it again until it gives 0 (everything is as good as the quality says). */
int c_video_sharpen(CVideo *v, int most, const uint8_t **data);
void c_video_free(CVideo *v);
/* ... and into an .mp4 file. Times in milliseconds, growing; a picture stays until the next one. */
typedef struct CMovie CMovie;
CMovie *c_movie_new(const char *path, int w, int h);
int c_movie_add(CMovie *m, const uint8_t *data, int bytes, int key, uint64_t time_ms);   /* what c_video_frame gave. < 0 = no room */
int c_movie_end(CMovie *m, uint64_t time_ms);           /* 0 = the file is whole */

/* --- Network (IPv4 over cable). Addresses: a.b.c.d = a<<24 | b<<16 | c<<8 | d --- */
int c_net_info(CNetInfo *out);
int c_tcp_listen(int port);             /* others may connect to this PC: a handle (only the SSH service, or with sudo) */
int c_tcp_accept(int listener, unsigned *ip, int *port);      /* who did: a connection handle, -C_EAGAIN = nobody now */
void c_tcp_unlisten(int listener);
int c_ssh(int what, CSsh *info);        /* signing in from another computer: C_SSH_... (info only for C_SSH_INFO) */
int c_ssh_check_code(const char *code); /* only the SSH service */
int c_ssh_me(char *out, int max);        /* how others reach this PC with ssh: "anna@192.168.1.20"; 0 = no network now ("anna@ADDRESS") */
/* the computers one signs in to with ssh, by name (/documents/.ssh/config, the usual format) */
#define C_SSH_HOSTS_FILE "/documents/.ssh/config"
typedef struct { char name[48], user[48], host[128]; int port; } CSshHost;
int c_ssh_hosts(CSshHost *list, int max);                        /* -> how many */
int c_ssh_host_save(const char *old, const CSshHost *h);         /* old: the name it had until now, or 0 */
int c_ssh_host_delete(const char *name);
int c_ssh_name_ok(const char *name);                             /* letters, digits, - _ . */
int c_ssh_forget(const char *key);      /* this computer may no longer sign in (key: "AAAA..." from C_SSH_LIST_FILE) */
int c_dns_lookup(const char *name, unsigned *ip, int timeout_ms);   /* 0 = ok; also takes "1.2.3.4" */
int c_tcp_connect(unsigned ip, int port, int timeout_ms);            /* handle >= 0, or < 0 */
int c_tcp_send(int h, const void *buf, int len);                     /* sends all of it; < 0 = error */
int c_tcp_send_some(int h, const void *buf, int len);                /* sends what goes right now: bytes taken, 0 = try later, < 0 error */
int c_tcp_recv(int h, void *buf, int max, int timeout_ms);           /* > 0 bytes, 0 = nothing in time, -1 = closed, < -1 error */
void c_tcp_close(int h);
int c_cores(CCoreInfo *info);                                        /* the cores: how busy, who runs where (returns how many) */
int c_runtime_version(const char *id, char *out, int max);   /* installed runtime ("java") -> "21.0.13"; -1 = not installed */
int c_cores_request(int n);                                          /* n cores to myself (0 = give back); returns how many I got */
int c_cores_enable(int on);                                          /* sudo: several cores on/off from the next start */
int c_ping(unsigned ip, int timeout_ms);                             /* round trip in ms, < 0 = no answer */
int c_ping_ex(unsigned ip, int timeout_ms, int ttl, CPingResult *r); /* only ttl routers far (traceroute): who answered */
const char *c_ip_text(unsigned ip);                                  /* "192.168.1.2" (shared buffer) */
int c_window_glass_top(CWindow *win, int pixels);         /* panel: no glass in its top strip */

/* --- Drag and drop between programs ---------------------------------------
   Start it while the left button is down in your window (after the mouse
   moved a few points): the system then carries it above everything, under
   the mouse, with your picture. The window below hears EV_DRAG_OVER and,
   where it is let go, EV_DROP: it reads what it got (c_drag_get), does the
   work itself (moves the files, keeps the app ...) and answers with
   c_drag_accept. You hear the answer as EV_DRAG_END (x = 1: taken). Esc
   while carrying: not taken. Your own windows hear it too (dropping on
   yourself is your own business: c_drag_accept(0) if you did it already). */
#define C_DRAG_FILES  1               /* text: full paths, one per line */
#define C_DRAG_APP    2               /* text: an app's name, as in /apps */
#define C_DRAG_DISTANCE 5             /* the mouse moves this many points with the button down: a drag starts */
int c_drag_start(int kind, const char *text, CWindow *picture);   /* picture: from c_canvas, at most C_DRAG_PICTURE square; or 0 */
int c_drag_get(int *kind, char *out, int max);   /* in EV_DRAG_OVER / EV_DROP: what it is -> its length (< 0: nothing for you) */
int c_drag_accept(int taken);                    /* the answer to EV_DROP */

/* The mouse pointer: hide it (0) while your window is the top window or you
   cover the whole screen with a panel (a film, a game, a show). It comes back
   by itself when that window closes or another one comes to the front.
   -> 0, or < 0 if you may not hide it now. */
int c_cursor_show(int visible);
/* Unpredictable bytes from the kernel's random source (the processor's RDRAND, mixed with the
   time counter): for keys, TLS, salts. 0 = ok */
int c_random_bytes(void *buf, size_t n);
/* Game mode: every core but one for the game, no glass, no power saving,
   notifications wait. what = C_GAME_... (abi.h): switch it, or ask about it */
int c_game_mode(int what);
/* Is a program with this name running? -> its pid, 0 = no */
int c_program_pid(const char *name);

/* The PC's numbers in one look (the game menu, overlays, Birdwatcher's cards) */
typedef struct {
    int cpu;                        /* the whole processor, percent (average of the working cores) */
    int cores, active;              /* cores there, cores working now */
    int core_load[64];              /* each core, percent */
    unsigned long long mem_used, mem_total;   /* bytes */
    int temp;                       /* processor, 1/10 degrees Celsius; 0 = not measured */
    int game_pid, fps;              /* game mode: the game and its pictures a second (0 = off) */
} CStats;
int c_stats(CStats *s);             /* 0 = ok */

/* Game overlays: little boxes over the game. PlayBird (the game menu) chooses
   and pins them, /system/core/overlays draws them. Settings (PlayBird's own, so only
   it may change them): "playbird.overlay.<n>" 0 off, 1 small, 2 big; ".x" / ".y"
   where (-1 = stacked at the top left). */
enum { C_OV_FPS, C_OV_CPU, C_OV_MEMORY, C_OV_TEMP, C_OV_CLOCK, C_OV_COUNT };
#define C_OV_SMALL_H 30
#define C_OV_BIG_W 220
#define C_OV_BIG_H 86
extern const char *const c_overlay_names[C_OV_COUNT];
int c_overlay_get(int n, int *x, int *y);               /* -> 0 off, 1 small, 2 big */
void c_overlay_set(int n, int size, int x, int y);
/* A picture in memory (no window) to draw on with all c_ functions; transparent at first */
int c_canvas(CWindow *c, int w, int h);
void c_canvas_free(CWindow *c);
int c_power_later(int mode, int seconds);    /* sudo: 1 = off, 2 = restart after seconds; 0 = cancel; -1 = seconds left */
int c_notify(const char *text);              /* a notification at the top right (like on the Mac) */
int c_wifi(int what, char *text, int max);  /* WiFi as text: 0 status, 1 scan, 2 networks, 3 connect (text in: "name\npassword"), 4 disconnect */
int c_wifi_status(CWifiStatus *st);                     /* WiFi for menus: card, state, network, saved network */
int c_wifi_networks(CWifiNet *list, int max);           /* networks found, strongest first -> how many */
int c_wifi_join(const char *name, const char *password);/* starts joining (password "" = open network); 0 = started */
void c_wifi_off(void);                                  /* leave the network (and do not join by itself) */
void c_wifi_forget(void);                               /* forget the saved network */
/* Keyboards and mice the user checked (setup: "type this code", "click the dot").
   0 = text: first line the check level (0 off, 1 usual, 2 strict), then "vvvv:pppp Name" per device;
   1 / 2 = remember the keyboard that typed last / the mouse that clicked last (its name back);
   3 / 4 / 5 = check level off / usual / strict; 6 = forget all. 1-6 need sudo (or the setup). */
int c_devices(int what, char *text, int max);
int c_hardware(CHwDevice *list, int max);   /* the device manager: every device and its driver */
int c_sensors(CHwSensor *list, int max);
void c_battery_retry(void);                /* C_BATTERY_FAILED: try again at the next start */
int c_battery(CBattery *b);                /* charge, plug, time left -> 0; b->state C_BATTERY_NONE = this PC has none */
void c_battery_text(const CBattery *b, char *out, int max);   /* "3 h 12 min left", "Charging, full in 40 min" ... */
/* a battery lying on its side, as full as it is; on = the colour of the outline; red when low, a flash when plugged in */
void c_draw_battery(CWindow *win, int x, int y, int w, int h, const CBattery *b, CColor on);
int c_spawn_ex(const CSpawn *s);           /* start a command: arguments, its 0/1/2, sudo (see CSpawn) -> pid */
int c_sudo_ticket(const char *password);    /* only for /system/bin/sudo: 0 = yes, -C_EPERM wrong/no, -C_EAGAIN wait, -C_EACCES locked */
/* Users (several people on one PC). Changing them needs sudo; the list does not. */
int c_users(CUser *list, int max);                          /* -> how many there are */
int c_user_add(const char *name, const char *password, unsigned rights);   /* rights: C_RIGHT_SUDO | C_RIGHT_LOGIN */
int c_user_delete(const char *name, int files_too);
int c_user_rights(const char *name, unsigned rights);
int c_user_password(const char *name, const char *password);   /* 0 / "" = no password */
int c_whoami(char *name, int max);                          /* the signed-in user, 0 = ok */
int c_reset_pc(void);                       /* needs sudo: erase everything of the user, restart (returns only on error) */    /* the device manager: temperatures, battery, fans */
int c_gpu(int what, char *text, int max);   /* graphics cards as text: 0 = list, 1 = Nvidia driver test (sudo) */
int c_disks(int what, int drive, unsigned long long block, char *text, int max);   /* drives as text: 0 = all + parts, 1 = one, 2 = block as hex (sudo) */
/* Putting Colibri on an SSD (the setup; else sudo). what: 0 = the choices as lines
   "nr<TAB>kind<TAB>drive<TAB>MB<TAB>drive name<TAB>parts" (first line "start<TAB>stick|drive"),
   1 = make the part (choice, size in MB for "free"/"empty"), 2 = format it, 3 = copy Colibri,
   4 = note for the boot menu, 5 = what went wrong. -> text length, 0/files copied, or < 0 */
int c_install(int what, int choice, unsigned long long size_mb, char *text, int max);
/* Is there a newer Colibri on a USB stick? 0 = u is filled in (u->state: C_UPDATE_...), < 0 = not now */
int c_update_look(CUpdate *u);
/* Install it (needs sudo). Restarts the PC; returns only when it did not work (u->error says why) */
int c_update_run(CUpdate *u);
/* The wallpaper (/system/wallpaper.raw) filling w x h real pixels. 1 = loaded */
int c_load_wallpaper(uint32_t *out, int w, int h);

/* --- Layout: the same building blocks in every app ------------------------------
   Every window is built the same way:
       +-----------+----------------------------------+
       | sidebar   | toolbar: title          [buttons] |
       |  item     |-----------------------------------|
       |  item     | content (groups of rows, lists)   |
       +-----------+-----------------------------------+
   All sizes follow an 8-pixel grid, so apps line up with each other. */
#define C_SPACE      8      /* the basic step: gaps are 8, 16 or 24 */
#define C_SIDEBAR_W  200
#define C_TOOLBAR_H  52
#define C_ROW_H      44     /* one row in a group */
#define C_BUTTON_H   30

/* Small symbols for sidebars (white on a coloured square) */
enum { C_SYM_NONE, C_SYM_INFO, C_SYM_APPEARANCE, C_SYM_APPS, C_SYM_KEYBOARD, C_SYM_FOLDER,
       C_SYM_DESKTOP, C_SYM_DOCUMENTS, C_SYM_SYSTEM, C_SYM_COMPUTER, C_SYM_FONTS, C_SYM_DOWNLOADS, C_SYM_NETWORK, C_SYM_USERS };
/* The WiFi fan (like on the Mac) in a box of s x s points: level 0..3 = how
   many arcs are bright (the point at the bottom is always bright), the rest
   in "off". level < 0 = everything in "off" (not connected). */
void c_draw_wifi(CWindow *win, int x, int y, int s, int level, CColor on, CColor off);
void c_draw_symbol(CWindow *win, int x, int y, int size, int symbol, CColor color);

typedef struct { const char *label; int symbol; CColor color; } CSidebarItem;
/* Sidebar on the left (full height). Returns the index of a clicked item, else -1. */
int c_sidebar(CWindow *win, CUi *ui, const char *heading, const CSidebarItem *items, int count, int selected);
/* Toolbar from x to the right edge: title on the left. Returns the y where content starts. */
int c_toolbar(CWindow *win, int x, const char *title);
/* Toolbar buttons, placed from the right edge to the left: *right starts at win->w */
int c_toolbar_button(CWindow *win, CUi *ui, int *right, int width, const char *label, int primary);
/* A group of rows on a card, like in Settings. c_group draws the heading and the card
   and returns the y of the first row; rows are C_ROW_H high. */
int c_group(CWindow *win, int x, int y, int w, const char *heading, int rows);
/* One row: label on the left, value on the right (value may be 0: place a control there) */
void c_group_row(CWindow *win, int x, int y, int w, int index, const char *label, const char *value);
/* Background colour of sidebars (glass-aware) */
CColor c_sidebar_color(void);

/* --- A terminal screen ------------------------------------------------------------
   What programs draw with control codes (like xterm), with colours and the lines that
   scrolled away. Two ways:
   - c_term_start runs a program in it (it sees a terminal as its 0, 1, 2). Then in your loop:
     c_term_event for every event, c_term_run often (0 = it has ended), c_term_draw.
   - you have the bytes yourself: c_term_feed; keys and answers come out of c_term_take.
   Ctrl+Shift+C / V copy and paste, Shift+Page Up and the wheel go back in the history. */
typedef struct CTerm CTerm;
CTerm *c_term_new(int cols, int rows);                  /* 0 = no memory */
void c_term_free(CTerm *t);
void c_term_resize(CTerm *t, int cols, int rows);
void c_term_cell(int *w, int *h);                       /* one character, in points */
void c_term_draw(CTerm *t, CWindow *win, int x, int y, CColor text, CColor ground, int active);   /* ground: already filled by you */
int c_term_event(CTerm *t, const CEvent *e, int x, int y);   /* x, y: where it is drawn. 1 = it was for the screen */
void c_term_scroll(CTerm *t, int lines);                /* > 0: back in the history */
int c_term_marked(CTerm *t);                            /* is text marked? */
void c_term_copy(CTerm *t);
void c_term_paste(CTerm *t);
void c_term_feed(CTerm *t, const char *bytes, int n);
int c_term_take(CTerm *t, char *out, int max);          /* what the program should get; -> bytes */
void c_term_sent(CTerm *t, int n);
int c_term_lines(CTerm *t);                             /* lines of text so far (leaves nano's screen) ... */
int c_term_line(CTerm *t, int line, char *out, int max);   /* ... and one of them */
int c_term_start(CTerm *t, const char *path, const char *const *argv, int argc);   /* -> pid, < 0 = no */
int c_term_run(CTerm *t, int *changed);                 /* 1 = it runs; changed: draw again */
int c_term_code(CTerm *t);                              /* how it ended (0 = fine) */
void c_term_stop(CTerm *t);
int c_term_raw(int fd);                                 /* does the program behind this terminal want every key at once? */

/* One line being typed, byte by byte as a terminal sends it (arrows, Home, End, Delete,
   Ctrl+A/E/U, up/down = the lines before). show gets what the screen must print; visible = 0
   for passwords: nothing is shown and the line is not kept. */
#define C_LINE_PAST 24
typedef struct {
    char line[1024];
    int n, at, done, esc, num;
    char past[C_LINE_PAST][200];
    int past_n, past_at;
} CLineEdit;
enum { C_LINE_MORE, C_LINE_READY, C_LINE_STOP, C_LINE_END };   /* READY: line, n bytes with its "\n"; STOP: Ctrl+C; END: Ctrl+D */
int c_line_type(CLineEdit *e, int byte, int visible, void (*show)(void *who, const char *t, int n), void *who);

/* --- Files: icons and opening (shared by Files, Desktop, Taskbar) ------------- */
void c_draw_folder_icon(CWindow *win, int x, int y, int size);
void c_draw_file_icon(CWindow *win, int x, int y, int size, const char *name);
/* App icon (app_dir/icon.rgba, C_ICON_SIZE square) for size x size POINTS: has (size*scale)^2 real
   pixels, ready for c_image; malloc'd, 0 if none */
uint32_t *c_load_app_icon(const char *app_dir, int size);
uint32_t *c_icon_scaled(const uint32_t *icon_rgba, int size);   /* a raw C_ICON_SIZE icon at any size (malloc'd) */
/* --- sudo: things that need the password ------------------------------------
   c_sudo(password, 0): 0 = allowed for 5 minutes, 1 = no password set yet,
   negative = wrong (C_EPERM) or too fast after a wrong one (C_EAGAIN).
   c_sudo(0, new) sets the first password (or a new one while allowed). */
int c_sudo(const char *password, const char *new_password);
const char *c_sudo_text(int r);             /* why c_sudo / c_sudo_ticket said no, in words ("" = it said yes) */

/* --- Settings store --------------------------------------------------------
   Remembered across restarts (saved in /system/settings.db with a checksum
   and a safety copy). A key without a dot belongs to your program:
   c_pref_set_int("font_size", C_PREF_INT, 14) in the text editor is stored
   as "texteditor.font_size". Keys with a dot ("system.dark") can be read by
   everyone; writing someone else's keys needs sudo. */
long long c_pref_int(const char *key, long long fallback);   /* bool, int, colour */
int c_pref_text(const char *key, char *out, int size);       /* 0 = found */
int c_pref_set_int(const char *key, int type, long long value);   /* type C_PREF_BOOL/INT/COLOR */
int c_pref_set_text(const char *key, const char *text);
int c_pref_delete(const char *key);
int c_pref_list(int index, char key[48]);                    /* -> type, <0 = no more */
int c_power_off(void);              /* needs sudo */
int c_crash_system(void);           /* = c_crash_test(C_CRASH_KERNEL): a real kernel crash (needs sudo) */
/* needs sudo: the fault simulator, to test Colibri's crash protection */
enum { C_CRASH_KERNEL, C_CRASH_HANG, C_CRASH_MCE, C_CRASH_RAM, C_CRASH_GPU, C_CRASH_CORRECTED, C_CRASH_NMI };
int c_crash_test(int kind);
int c_disk_info(CDiskInfo *info);   /* the stick Colibri saves to: size, free space */

/* 1, or 2 on Retina screens (1 point = 2 x 2 pixels) */
int c_scale(void);
void c_draw_app_letter_icon(CWindow *win, int x, int y, int size, const char *name);
int c_is_text_file(const char *name);
/* Save a document safely: makes the folders, writes "<path>.tmp", then puts it in place of
   the file in one step. A crash or a full stick never loses the old file. 0 = saved, < 0 = not.
   For programs that write piece by piece (fprintf ...): c_save_begin opens "<path>.tmp"
   (0 = could not), c_save_end closes it and puts it in place (0 = saved). */
int c_save_file(const char *path, const void *data, size_t n);
struct CFile *c_save_begin(const char *path);    /* (a FILE *) */
int c_save_end(struct CFile *f, const char *path);
/* The app that opens files like this one: an app lists its file endings in
   apps/<name>/opens.txt (e.g. "pbird"). path gets the program; 1 = found */
int c_app_for_file(const char *name, char *path, int max);
int c_remove_all(const char *path);     /* a file, or a folder with everything in it */
/* Move a file or folder into a folder (keeps its name): 1 = moved, 0 = it is there already,
   < 0 = not (a folder into itself, the name is taken there ...: it says why with c_notify) */
int c_move_into(const char *path, const char *folder);
int c_is_app_dir(const char *path);        /* folder that contains a program (Name.app) */
int c_is_app_file(const char *name);       /* ends in ".app": a program */
const char *c_path_name(const char *path);              /* "/documents/a.page" -> "a.page" */
int c_ends_with(const char *s, const char *end);        /* 1 = s ends with end (big or small letters alike) */
/* The program in an app folder, e.g. "/apps/powerbird" -> "/apps/powerbird/PowerBird.app"
   (older apps: ".../program"). 1 = found */
int c_app_program(const char *folder, char *out, int max);
/* Start an app by its folder name in /apps, e.g. c_spawn_app("texteditor", file); file may be 0 */
int c_spawn_app(const char *app, const char *file);
/* Open like a double click: folder -> Files, app folder -> start it,
   text file -> Text Editor. Returns < 0 if there is no program for it. */
int c_open_path(const char *path);
/* A shortcut to an app: a small file "Settings.shortcut" (its text: the app's folder name in
   /apps). The desktop and Files show it with the app's icon, c_open_path starts the app.
   c_shortcut_make: into this folder, name gets the file's name; 0 = there it is (also when it was already).
   c_shortcut_app: is this file a shortcut? 1 = yes, app gets the app's folder name (it may be gone by now) */
#define C_SHORTCUT ".shortcut"
int c_shortcut_make(const char *app, const char *folder, char *name, int max);
int c_shortcut_app(const char *path, char *app, int max);
int c_is_system_path(const char *path);                    /* (whole path) part of the system: changing it needs sudo */
void c_shown_name(const char *file, char *out, int max);    /* a file's name as people see it: "Settings.shortcut" -> "Settings" */
void c_app_title(const char *app, char *out, int max);  /* the name an app shows: "texteditor" -> "Text Editor" */

/* --- Office apps: the same layout for PowerBird, PageBird, CountBird --------------
   One look for all office apps (PowerBird is the model). The window is built like this:
     [File] Home  Insert  Design ...                      [undo][redo][save] [> Present]   tabs row
     [big ] [small]  |  [Inter      v][24 v][A+][A-]  |  ...                                 ribbon
     [btn ] [small]  |  [B][U][A v]                   |
        Slides       |           Font                 |                                    group labels
     +--------+--------------------------------------------------------------------------+
     | pages  |  your document                                                           |
     +--------+--------------------------------------------------------------------------+
     Page 1 of 3      Design: Ocean     Saved                                       70 %   status bar
   Immediate mode like all controls: draw everything again every frame. Example:
       static COffice of;                                  once: c_office_init(&of, &win, &ui, C_RGB(229, 84, 44));
       draw():
           c_office_input(&of, popup_open ? &no_clicks : &ui);
           if (c_office_tabs(&of, tab_names, 3, &tab)) c_office_popup_open(&of, MY_FILE_MENU, 12, 36);
           if (c_office_primary(&of, 104, "Present", C_OFFICE_ICON_PLAY_WHITE)) ...   (from the right)
           if (c_office_quick(&of, C_OFFICE_ICON_SAVE, 0)) save();
           x = C_OFFICE_LEFT;                              ribbon: x moves to the right
           if (c_office_button(&of, x, C_OFFICE_ROW1, 54, C_OFFICE_BIG_H, "Paste", C_OFFICE_ICON_PASTE, 0)) paste();
           if (c_office_button(&of, x + 58, C_OFFICE_ROW1, 74, C_OFFICE_SMALL_H, "Cut", C_OFFICE_ICON_CUT, 0)) cut();
           if (c_office_button(&of, x + 58, C_OFFICE_ROW2, 74, C_OFFICE_SMALL_H, "Copy", C_OFFICE_ICON_COPY, 0)) copy();
           x = c_office_group(&of, x, x + 136, "Clipboard");   label + line; returns where the next group starts
           ... your document, c_office_pages(...), c_office_status(...)
           popups last: switch (c_office_popup(&of, &ui)) { case MY_FILE_MENU:
                            c_office_popup_frame(&of, 230, 3 * 34 + 12);
                            if (c_office_menu_item(&of, 0, 34, "New", "Ctrl+N", 0)) ...
                        } c_office_popup_end(&of, &ui);
   Buttons: state 0 = normal, 1 = on (highlighted), -1 = off (greyed, not clickable).
   Sizes are points; all functions return 1 (or an index) when clicked. */
#define C_OFFICE_TABS_H     38
#define C_OFFICE_RIBBON_H   64      /* kept flat: the document needs the room */
#define C_OFFICE_TOP        (C_OFFICE_TABS_H + C_OFFICE_RIBBON_H)   /* where the document area starts */
#define C_OFFICE_STATUS_H   28
#define C_OFFICE_PANEL_W    196     /* the pages on the left */
#define C_OFFICE_LEFT       10      /* first ribbon control */
#define C_OFFICE_ROW1       (C_OFFICE_TABS_H + 5)    /* ribbon: upper row (and big buttons) */
#define C_OFFICE_ROW2       (C_OFFICE_ROW1 + 28)     /* ribbon: lower row */
#define C_OFFICE_BIG_H      54      /* big button: symbol above, label below (both rows) */
#define C_OFFICE_SMALL_H    26      /* small button: symbol left, label right */
#define C_OFFICE_TILE_W     216     /* start screen pictures (real pixels: times win->scale) */
#define C_OFFICE_TILE_H     122
#define C_OFFICE_COLOR_NONE 0x00000000u   /* colour buttons and palette: "no colour" */
#define C_OFFICE_COLOR_AUTO 0x00FFFFFEu   /* ... and "automatic" */

/* Symbols for buttons. Numbers from C_OFFICE_ICON_APP on are drawn by the app (COffice.app_icon). */
enum { C_OFFICE_ICON_NONE, C_OFFICE_ICON_DELETE, C_OFFICE_ICON_PASTE, C_OFFICE_ICON_CUT, C_OFFICE_ICON_COPY,
       C_OFFICE_ICON_BOLD, C_OFFICE_ICON_ITALIC, C_OFFICE_ICON_UNDERLINE, C_OFFICE_ICON_STRIKE,
       C_OFFICE_ICON_LEFT, C_OFFICE_ICON_CENTER, C_OFFICE_ICON_RIGHT, C_OFFICE_ICON_JUSTIFY, C_OFFICE_ICON_BULLETS,
       C_OFFICE_ICON_VTOP, C_OFFICE_ICON_VMID, C_OFFICE_ICON_VBOT, C_OFFICE_ICON_FILL, C_OFFICE_ICON_OUTLINE,
       C_OFFICE_ICON_FRONT, C_OFFICE_ICON_BACK, C_OFFICE_ICON_TEXTBOX, C_OFFICE_ICON_PICTURE,
       C_OFFICE_ICON_PLAY, C_OFFICE_ICON_PLAY_HERE, C_OFFICE_ICON_PREVIEW, C_OFFICE_ICON_UNDO, C_OFFICE_ICON_REDO,
       C_OFFICE_ICON_SAVE, C_OFFICE_ICON_GROW, C_OFFICE_ICON_SHRINK, C_OFFICE_ICON_TEXTCOLOR, C_OFFICE_ICON_ALIGN,
       C_OFFICE_ICON_STAR, C_OFFICE_ICON_DUPLICATE, C_OFFICE_ICON_COUNT, C_OFFICE_ICON_APP = 1000 };

typedef struct {
    CWindow *win;
    CUi *ui;                    /* the input the controls look at (see c_office_input) */
    CColor app_color;           /* colour of the File button: the app's own colour */
    int font_small, font_small_bold, font_tiny;     /* Inter 13, Inter SemiBold 13, Inter 11 */
    int right;                  /* tabs row: the next quick button ends here (moves left) */
    void (*app_icon)(CWindow *win, int icon, int x, int y, int size, CColor color);   /* own symbols, may be 0 */
    int popup, popup_x, popup_y, popup_w, popup_h, popup_fresh;   /* the open popup (0 = none) */
} COffice;

void c_office_init(COffice *of, CWindow *win, CUi *ui, CColor app_color);
/* The input for the next controls: the real CUi, or one without clicks while a popup or dialog is open */
void c_office_input(COffice *of, CUi *ui);
int c_office_hover(COffice *of, int x, int y, int w, int h);
int c_office_clicked(COffice *of, int x, int y, int w, int h);  /* pressed and released inside */
CColor c_office_hover_color(void);              /* the light background under the mouse */
CColor c_office_tint(int alpha);                /* the accent colour, see-through (0..255) */
void c_office_icon(COffice *of, int icon, int x, int y, int size, CColor color);
/* Filled shape with smooth edges, corners in REAL pixels (x, y pairs). Several contours: counts[i]
   corners each; even_odd = 1 makes holes (for outlines). */
void c_office_polygon(CWindow *win, const float *xy, const int *counts, int contours, CColor color, int even_odd);

/* Tabs row: File button (app colour), the tabs, the line below. 1 = File was clicked. */
int c_office_tabs(COffice *of, const char *const *names, int count, int *tab);
/* Buttons at the right end of the tabs row, from right to left (call after c_office_tabs) */
int c_office_primary(COffice *of, int w, const char *label, int icon);    /* accent button, e.g. Present */
int c_office_quick(COffice *of, int icon, int state);                     /* small symbol button */

/* Ribbon */
int c_office_button(COffice *of, int x, int y, int w, int h, const char *label, int icon, int state);
int c_office_dropdown(COffice *of, int x, int y, int w, int h, const char *text);    /* field with an arrow */
/* Button with a colour bar under the symbol (C_OFFICE_COLOR_AUTO / _NONE allowed) and an arrow;
   open your palette popup at (x, y + C_OFFICE_SMALL_H + 2) when it returns 1 */
int c_office_color_button(COffice *of, int x, int y, int w, const char *label, int icon, CColor shown);
/* Ends a group: label below it, a line after it. Returns the x where the next group starts. */
int c_office_group(COffice *of, int x0, int x1, const char *label);

/* Popups (menus, palettes, pickers) under a button. Draw them LAST, with the real input. */
void c_office_popup_open(COffice *of, int id, int x, int y);
int c_office_popup(COffice *of, CUi *ui);       /* the open popup's id (0 = none); the opening click does not count */
void c_office_popup_frame(COffice *of, int w, int h);       /* the card; keeps it inside the window */
int c_office_menu_item(COffice *of, int row, int row_h, const char *label, const char *hint, int checked);
void c_office_menu_line(COffice *of, int row, int row_h);   /* a thin line above this row */
void c_office_popup_close(COffice *of);
void c_office_popup_end(COffice *of, CUi *ui);  /* a click outside closes it */
/* Colour palette: first your own row (e.g. the colours of the design; shown[] = how they look, may be 0),
   then the standard colours. Returns the y below it; *chosen = 1 and *out set on a click. */
int c_office_palette(COffice *of, int x, int y, const char *row_label, const CColor *row, const CColor *shown,
                     int count, int *chosen, CColor *out);

/* A question in the middle of the window (dark behind it):
   1 = first button (accent, right), 2 = second, 3 = Cancel (left), 0 = nothing yet */
int c_office_ask(COffice *of, const char *title, const char *text, const char *yes, const char *no);

/* Status bar at the bottom: left part, middle part, a short message (accent), right part. Any may be 0. */
void c_office_status(COffice *of, const char *left, const char *middle, const char *message, const char *right);

/* Pages on the left (slides, pages, sheets): small pictures with numbers */
typedef struct {
    uint32_t **pictures;        /* count of them, (thumb_w * scale) x (thumb_h * scale) real pixels; 0 = grey */
    int count, current;
    int thumb_w, thumb_h;       /* 0: 148 x 83 (16:9) */
    int focused;                /* the panel has the keyboard: the current one is filled */
    int drop;                   /* while dragging: line before this page, else -1 */
    const unsigned char *marks; /* 1 = small star beside the number (e.g. "has a transition"), may be 0 */
} COfficePages;
void c_office_pages(COffice *of, const COfficePages *p, int *scroll);
int c_office_page_at(const COfficePages *p, int y, int scroll);    /* page under y (count = after the last) */

/* Start screen: choose a template (or open a file) before the editor opens.
   pictures: C_OFFICE_TILE_W x C_OFFICE_TILE_H points each (times scale real pixels), 0 = still grey.
   Returns the template's index, C_OFFICE_START_OPEN, C_OFFICE_START_RECENT + n, or -1. */
#define C_OFFICE_START_OPEN   -2
#define C_OFFICE_START_RECENT 1000
typedef struct {
    const char *app_name, *subtitle;            /* "PowerBird", "Choose a design for your new presentation" */
    const char *const *names;
    uint32_t *const *pictures;
    int count;
    const char *const *recent;                  /* full paths, newest first */
    int recent_count;
} COfficeStart;
int c_office_start(COffice *of, const COfficeStart *s);
/* The documents opened or saved last (in the app's own settings: recent0, recent1 ...), newest first.
   _load fills list with the ones that are still there, without skip (e.g. the open one; 0 = none),
   and returns how many (at most max). */
#define C_OFFICE_RECENT 6
void c_office_recent_remember(const char *path);
int c_office_recent_load(char list[][256], int max, const char *skip);
/* The window title: "Untitled" or the file's name, with " \u2022" (a dot) when it has unsaved changes */
void c_office_title(COffice *of, const char *path, int modified);
/* The coloured band of the start screen, for other pages too (a welcome page, an about box ...):
   app colour, greeting and date, title, subtitle, a hummingbird, sparkles and a white button
   (button 0 = none). 1 = the button was clicked. The start screen uses x 0, y 0, the full width, h 136. */
int c_office_banner(COffice *of, int x, int y, int w, int h, const char *title, const char *subtitle, const char *button);

/* Drawing helpers for every app (also in sdk/lib/office.c) */
CColor c_shade(CColor c, int percent);          /* lighter (+percent) or darker (-percent) */
/* part of the way from colour a to colour b: t = 0 (a) .. 255 (b), all four channels.
   (Not c_mix below: that lays a see-through colour over a pixel.) */
static inline uint32_t c_color_mix(uint32_t a, uint32_t b, uint32_t t) {
    uint32_t rb = (a & 0xFF00FF) * (255 - t) + (b & 0xFF00FF) * t;          /* two channels at once */
    uint32_t ag = ((a >> 8) & 0xFF00FF) * (255 - t) + ((b >> 8) & 0xFF00FF) * t;
    rb = ((rb + 0x800080 + (((rb + 0x800080) >> 8) & 0xFF00FF)) >> 8) & 0xFF00FF;   /* / 255, rounded */
    ag = ((ag + 0x800080 + (((ag + 0x800080) >> 8) & 0xFF00FF)) >> 8) & 0xFF00FF;
    return (ag << 8) | rb;
}
/* colour c with extra opacity a (0..255) over pixel d; for loops over real pixels */
static inline uint32_t c_mix(uint32_t d, uint32_t c, uint32_t a) {
    uint32_t da = d >> 24, na, r, g, b;
    a = a * (c >> 24) / 255;
    if (a == 0) return d;
    if (a >= 255 || da == 0) return (a << 24) | (c & 0xFFFFFF);
    if (da == 255) {
        uint32_t rb = (c & 0xFF00FF) * a + (d & 0xFF00FF) * (255 - a);
        uint32_t gg = (c & 0xFF00) * a + (d & 0xFF00) * (255 - a);
        rb = ((rb + 0x800080 + ((rb >> 8) & 0xFF00FF)) >> 8) & 0xFF00FF;
        gg = ((gg + 0x8000 + ((gg >> 8) & 0xFF00)) >> 8) & 0xFF00;
        return 0xFF000000u | rb | gg;
    }
    na = a + da * (255 - a) / 255;
    r = (((c >> 16) & 255) * a + ((d >> 16) & 255) * da * (255 - a) / 255) / na;
    g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * da * (255 - a) / 255) / na;
    b = ((c & 255) * a + (d & 255) * da * (255 - a) / 255) / na;
    if (r > 255) r = 255;               /* rounding can go one over */
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (na << 24) | (r << 16) | (g << 8) | b;
}
/* a picture (pw x ph pixels) smoothly into a rectangle in points; cover = 1: fill it, cut off the rest */
void c_image_scaled(CWindow *win, int x, int y, int w, int h, const uint32_t *px, int pw, int ph, int cover);
void c_downscale(const uint32_t *src, int sw, int sh, int stride, uint32_t *dst, int dw, int dh);   /* average */
void c_thick_line(CWindow *win, float x0, float y0, float x1, float y1, float width, CColor color, int arrow);  /* points */

/* UTF-8: read the next character / append one */
int c_utf8_decode(const char **s);
int c_utf8_encode(char *dst, int ch);   /* returns bytes written */
/* UTF-8 cursor steps in a text of n bytes (n < 0: up to its 0): where the next / previous
   character starts (byte positions), and how many characters there are */
int c_utf8_next(const char *s, int n, int i);
int c_utf8_prev(const char *s, int i);
int c_utf8_count(const char *s, int n);

#ifdef __cplusplus
}
#endif
