/* Colibri OS -- the interface between programs and the kernel.
   BOTH sides use this file (kernel and programs). Only numbers and
   structs, no code.

   System calls work like on Linux, through the "syscall" instruction:
     rax = number, rdi rsi rdx r10 r8 r9 = arguments, result in rax
     (negative = error, e.g. -2 = file not found)
   Numbers below 500 are the same as on Linux. */
#pragma once

/* --- Like Linux ----------------------------------------------------------- */
#define SYS_READ            0
#define SYS_WRITE           1
#define SYS_OPEN            2
#define SYS_CLOSE           3
#define SYS_FSTAT           5
#define SYS_LSEEK           8
#define SYS_SIGACTION       13  /* (signal, act, old): see kernel/signal.c */
#define SYS_IOCTL           16  /* (fd, request, arg): terminal size, echo on/off (TCGETS/TCSETS/TIOCGWINSZ) */
#define SYS_PIPE            22
#define SYS_DUP             32
#define SYS_DUP2            33
#define SYS_WAIT4           61  /* (pid, status*, options): wait for a program it started; status = code << 8 */
#define SYS_FCNTL           72
#define SYS_GETCWD          79
#define SYS_CHDIR           80
#define SYS_RENAME          82
#define SYS_GETPPID         110
#define SYS_PIPE2           293
#define SYS_MMAP            9
#define SYS_MUNMAP          11
#define SYS_BRK             12
#define SYS_NANOSLEEP       35
#define SYS_GETPID          39
#define SYS_READLINK        89  /* (path, buf, max) -> length; only "/proc/self/exe": the program's own file */
#define SYS_EXIT            60
#define SYS_UNAME           63
#define SYS_MKDIR           83
#define SYS_UNLINK          87
#define SYS_FTRUNCATE       77
#define SYS_MEMFD_CREATE    319 /* (name, flags) -> a file that is only memory: ftruncate it to a size, mmap it, give it to a program you start */
#define SYS_GETTIMEOFDAY    96
#define SYS_GETDENTS64      217
#define SYS_CLOCK_GETTIME   228
#define SYS_EXIT_GROUP      231

/* Error numbers (like Linux, returned negative) */
#define C_ENOENT    2
#define C_EIO       5   /* a drive did not do it */
#define C_EBADF     9
#define C_ENOMEM    12
#define C_EPERM     1
#define C_EAGAIN    11  /* wait a moment (e.g. after wrong passwords) */
#define C_EACCES    13  /* not allowed at all right now (e.g. locked after 10 wrong passwords) */
#define C_EFAULT    14
#define C_EBUSY     16  /* a program that is open (close it, or use sudo) */
#define C_EEXIST    17
#define C_ENOTDIR   20
#define C_EISDIR    21
#define C_EINVAL    22
#define C_EMFILE    24
#define C_ENOTTY    25  /* not a terminal */
#define C_EPIPE     32  /* nobody reads the pipe any more */
#define C_ECHILD    10  /* no such child program */
#define C_E2BIG     7   /* too many arguments */
#define C_ENOTEMPTY 39
#define C_ENOSPC    28
#define C_EFBIG     27  /* the file would be too big (the stick's FAT32: 4 GB - 1 byte) */
#define C_ENOSYS    38
#define C_ENETUNREACH 101
#define C_ECONNRESET  104
#define C_ENOTCONN    107
#define C_ETIMEDOUT   110
#define C_ECONNREFUSED 111

/* open() flags (like Linux) */
#define C_O_RDONLY  0
#define C_O_WRONLY  1
#define C_O_RDWR    2
#define C_O_CREAT   0x40
#define C_O_TRUNC   0x200
#define C_O_APPEND  0x400
#define C_O_DIRECTORY 0x10000

/* --- Colibri only: windows and system ------------------------------------- */
#define SYS_WINDOW_NEW      500 /* (width|flags, height, title, &buffer) -> window id */
#define SYS_WINDOW_PRESENT  501 /* (id, x, y, w, h): show this part again (w=0: all) */
#define SYS_EVENT           502 /* (&event, timeout_ms) -> 1 = got one, 0 = none */
#define SYS_WINDOW_CLOSE    503 /* (id) */
#define SYS_SPAWN           504 /* (path, file or 0) -> process id; file becomes argv[1] */
#define SYS_WINDOW_TITLE    505 /* (id, title) */
#define SYS_SETTING_GET     506 /* (nr) -> value */
#define SYS_SETTING_SET     507 /* (nr, value) */
#define SYS_SYSINFO         508 /* (&info) */
#define SYS_PROCESSES       509 /* (&list, max) -> count */
#define SYS_KILL            510 /* (pid): end another program */
#define SYS_WINDOW_RESIZE   511 /* (id, width, height, &buffer): change size */
#define SYS_WINDOW_MOVE     512 /* (id, x, y): place a window (panels only) */
#define SYS_WINDOWS         513 /* (&list, max) -> count: all normal windows (for the taskbar) */
#define SYS_WINDOW_ACTION   514 /* (id, action): WA_* on any window (for the taskbar) */
#define SYS_REBOOT          515 /* () restart the PC (taskbar, or after sudo) */
#define SYS_SUDO            516 /* (password, new password) -> 0 ok for 5 min, 1 no password yet, <0 no */
#define SYS_POWEROFF        517 /* () switch the PC off -- needs sudo */
#define SYS_CRASH           518 /* () crash the whole system on purpose (test) -- needs sudo */
#define SYS_PREF_GET        519 /* (key, &value, size) -> C_PREF_* type, <0 = not there */
#define SYS_PREF_SET        520 /* (key, type, &value, length): type 0 deletes; others' keys need sudo */
#define SYS_PREF_LIST       521 /* (index, &key[48]) -> type, <0 = no more */
#define SYS_LOCK            522 /* () show the lock screen; -C_EPERM if there is no password yet */
#define SYS_NET_DEVICES     523 /* (&pairs, max) -> count: network cards (vendor|device<<16, class<<8>>8) */
#define SYS_GPU             524 /* (what = C_GPU_..., &text, max) graphics cards and the Nvidia driver */
#define SYS_NOTIFY          525 /* (&text, length) a notification at the top right, with the app's icon and name */
#define SYS_WINDOW_GLASS_TOP 527 /* (id, pixels) panel: no glass in its top strip (the dock: room for jumping icons) */
#define SYS_MENU_SET        528 /* (id, &text, length) the window's menus for the menu bar (see c_menu_set) */
#define SYS_MENU_GET        529 /* (id, &text, max) -> length: a window's menus (for the taskbar) */
#define SYS_NET_INFO        531 /* (CNetInfo *) */
#define SYS_DNS             532 /* (name, unsigned *ip, timeout ms) waits for the answer */
#define SYS_TCP_CONNECT     533 /* (ip, port, timeout ms) -> handle */
#define SYS_TCP_SEND        534 /* (h, buf, len, 1 = do not wait) -> bytes taken (waits while the buffer is full, else 0) */
#define SYS_TCP_RECV        535 /* (h, buf, max, timeout ms) -> bytes, 0 = none in time, -1 = closed */
#define SYS_TCP_CLOSE       536 /* (h) */
#define SYS_TCP_LISTEN      591 /* (port) -> listen handle: others may connect to this PC there (only the SSH service, or with sudo) */
#define SYS_TCP_ACCEPT      592 /* (listen handle, unsigned peer[2]: ip, port) -> connection handle, -C_EAGAIN = nobody now */
#define SYS_TCP_UNLISTEN    593 /* (listen handle) */
#define SYS_SSH             590 /* (what = C_SSH_..., CSsh * or code) signing in from another computer (kernel/ssh.c) */
#define SYS_CAPTURE         594 /* (what = C_CAP_..., handle or text, CCapture *) seeing the screen, after the person allowed it (kernel/capture.c) */
#define SYS_WINDOW_MIN_SIZE 539 /* (id, width, height): the window is never made smaller than this (0, 0 = the usual) */
#define SYS_WINDOW_TITLE_COLOR 540
#define SYS_HARDWARE        551 /* (CHwDevice *list, max) -> count: every device in the PC and its driver (device manager) */
#define SYS_RESET_PC        553 /* () sudo: erase everything of the user and restart -- like a new PC (does not return) */
#define SYS_HW_SENSORS      552 /* (CHwSensor *list, max) -> count: temperatures, battery, fans (device manager) */
#define SYS_SPAWN_EX        561 /* (CSpawn *): start a command with arguments, its input/output, sudo, folder */
#define SYS_SUDO_TICKET     562 /* (password or 0 or -1): only /system/bin/sudo -- see kernel/process.c */
#define SYS_USERS           563 /* (CUser *list, max) -> count: everyone who has an account on this PC */
#define SYS_USER_ADD        564 /* sudo: (name, password or 0, rights) */
#define SYS_USER_DELETE     565 /* sudo: (name, 1 = their files too) -- not the signed-in one, not the last with sudo */
#define SYS_USER_RIGHTS     566 /* sudo: (name, rights) */
#define SYS_USER_PASSWORD   567 /* sudo: (name, new password or 0 = none) -- your own: c_sudo(old, new) */
#define SYS_DISK_INFO       560 /* (CDiskInfo *) the stick Colibri saves to (df) */
#define SYS_DEVICES         550 /* (what, &text, max): keyboards and mice the user checked -- see c_devices_* */
#define SYS_WIFI            538 /* (what, &text, max) -> length: 0 status, 1 scan, 2 networks, 3 connect (text in: "name\npassword"), 4 disconnect */
#define SYS_DRAG_START      569 /* (kind, text, len, pixels, size) while the button is down in your window: carry it (see c_drag_start) */
#define SYS_DRAG_GET        570 /* (&kind, buffer, max) -> length: what is carried over / dropped on your window */
#define SYS_DRAG_ACCEPT     571 /* (yes) the answer to EV_DROP */
#define SYS_GAME_MODE       573 /* (what) one of C_GAME_... below */
/* SYS_GAME_MODE: what to do or ask */
#define C_GAME_OFF          0   /* game mode off (the game itself, the game menu, or sudo) */
#define C_GAME_ME           1   /* game mode for me -> cores I got */
#define C_GAME_FRONT        2   /* for the game the menu was opened over (game menu or sudo) -> cores it got */
#define C_GAME_WHO          (-1)    /* -> pid of the game, 0 = off */
#define C_GAME_FPS          (-2)    /* -> the game's pictures a second */
#define C_GAME_FRONT_PID    (-3)    /* -> the program Win+G was pressed over */
#define SYS_CURSOR          572 /* (visible) hide the mouse pointer (0) or show it again (1): see c_cursor_show */
#define SYS_INSTALL         576 /* (what | choice << 8, size in MB, &text, max): put Colibri on an SSD (setup / sudo); see install.c */
/* SYS_INSTALL what: the steps, in this order */
#define C_INSTALL_LIST      0   /* the choices as text */
#define C_INSTALL_PART      1   /* make Colibri's part (choice, size in MB for "free" / "empty") */
#define C_INSTALL_FORMAT    2   /* FAT32 on it */
#define C_INSTALL_COPY      3   /* copy Colibri -> files copied */
#define C_INSTALL_BOOT_NOTE 4   /* note for the boot menu, made at the next start from the stick */
#define C_INSTALL_ERROR     5   /* what went wrong, as text */
#define SYS_UPDATE          577 /* (what, CUpdate *): 0 = is there a newer Colibri on a stick? 1 = install it (sudo / setup; restarts the PC) */
#define SYS_DISKS           575 /* (what | drive << 8, block, &text, max) -> length: 0 = drives + parts, 1 = one drive, 2 = one block as hex (sudo) */
#define SYS_RANDOM          574 /* (buffer, n <= 4096) unpredictable bytes from the kernel (kernel/cpu.c random_bytes) */
#define SYS_BATTERY         578 /* (CBattery *) the battery, also whether there is one at all (kernel/power.c); (0) = C_BATTERY_FAILED: try again at the next start */
#define SYS_SOUND           579 /* (C_SOUND_..., a, b): playing sound (kernel/sound.c); the volume is SET_VOLUME / SET_MUTE */
#define SYS_CORES           568 /* (what, a, b): 0 = info into CCoreInfo a; 1 = I want a cores of my own (returns how many); 2 = sudo: several cores on (a=1) / off from the next start */
#define SYS_PING            537 /* (ip, timeout ms, ttl, &CPingResult) -> round trip in ms; ttl 0 = normal (traceroute: 1, 2, 3 ...) */
#define SYS_MENU_PICK       530 /* (id, item) taskbar only: sends EV_MENU with x = item to the window's program */
#define SYS_POWER_LATER     526 /* (mode, seconds) sudo: 1 = switch off, 2 = restart after that time; 0 = cancel; -1 = seconds left (0 = nothing planned) */

#define SYS_CLIPBOARD       595 /* (C_CLIPBOARD_..., text, length): what was copied last, for every program */
enum { C_CLIPBOARD_SET, C_CLIPBOARD_GET };      /* GET: -> the whole length, even when the room was smaller */
#define C_CLIPBOARD_MAX     (4 << 20)

#define SYS_EVENT_FD        596 /* () -> a file number that poll / epoll see readable while an event waits (SYS_EVENT) */

/* Services: programs that run for others (kernel/services.c). Each package can bring one: service.txt */
#define SYS_MEMINFO         598 /* (&CMemInfo): where the working memory goes */
#define SYS_WINDOW_FOR      600 /* (window, pid): the window shows that program's work (the Wayland app for Firefox ...): the dock counts it as that program's app */
#define SYS_CURSOR_IMAGE    599 /* (window, pixels, w | h << 16, hx | hy << 16): its own mouse pointer over it; pixels 0: one of Colibri's (w = C_POINTER_..., 0 = the arrow) */

/* Colibri's mouse pointers a program may choose over its window (c_cursor_shape) */
#define C_POINTER_ARROW     0
#define C_POINTER_LEFT_RIGHT 1
#define C_POINTER_UP_DOWN   2
#define C_POINTER_DIAGONAL  3   /* top left - bottom right */
#define C_POINTER_DIAGONAL2 4   /* top right - bottom left */
#define C_POINTER_TEXT      5
#define C_POINTER_HAND      6   /* a link, something to press */
#define C_POINTER_CROSS     7
#define C_POINTER_MOVE      8
#define C_POINTER_BUSY      9
#define SYS_SERVICES        597 /* (C_SERVICES_GET, index, 0, &CService) -> how many there are; (C_SERVICES_..., 0, name, 0): sudo */
enum { C_SERVICES_GET, C_SERVICES_START, C_SERVICES_STOP, C_SERVICES_OFF, C_SERVICES_ON };
enum { C_SERVICE_ALWAYS, C_SERVICE_NEEDED, C_SERVICE_KNOCK };                      /* when it starts */
enum { C_SERVICE_WAITING, C_SERVICE_RUNNING, C_SERVICE_OFF, C_SERVICE_FAILED };    /* how it is now */
typedef struct {
    char name[32];
    char dir[96];               /* the package it comes with: /system/core/wayland, /system/runtimes/x11 ... */
    char knock[100];            /* C_SERVICE_KNOCK: the name programs connect to */
    int start, state, pid;
    int system;                 /* part of the system itself: it cannot be switched off */
} CService;

/* types in the settings store (numbers are 8 bytes, int64) */
#define C_PREF_BOOL     1
#define C_PREF_INT      2
#define C_PREF_COLOR    3   /* 0xRRGGBB */
#define C_PREF_TEXT     4

/* Settings */
#define SET_GLASS       1   /* 1 = glass look on */
#define SET_DARK        2   /* 1 = dark mode */
#define SET_ACCENT      3   /* accent colour 0xRRGGBB */
#define SET_SCALE       4   /* read only: 2 = Retina (1 point = 2 x 2 pixels), else 1 */
#define SET_GLASS_LOCKED 5  /* read only: 1 = this PC is too slow for glass (speed test at start);
                               only "sudo glass on" in the terminal turns it on anyway */
#define SET_GLASS_SPEED 6   /* read only: ms one whole screen of glass takes on this PC */
#define SET_WALLPAPER   7   /* the wallpaper's number: /system/wallpapers/<nr>-<name>.qoi (unpacked to /system/wallpaper.raw) */
#define SET_POWER_SAVE  8   /* 1 = power saving (laptops): fewer pictures a second, no glass, the processor rests more */
#define SET_BRIGHTNESS  9   /* the screen's brightness, C_BRIGHTNESS_MIN..100 percent (kernel/brightness.c) */
#define SET_BRIGHTNESS_REAL 10  /* read only: 1 = the screen's light itself, 0 = only the picture is darkened (saves no power) */
#define C_BRIGHTNESS_MIN 5  /* never all black */
#define SET_LANGUAGE    11  /* the system language: C_LANG_... Everyone gets EV_REDRAW when it changes (c_tr, sdk/langtab.h) */
#define C_LANG_EN       0
#define C_LANG_DE       1
#define C_LANG_COUNT    2
#define SET_DOCK_SIZE   13  /* the dock's icons, 36..72 points (52 usual); everyone gets EV_REDRAW ("system.dock_size") */
#define SET_KEYBOARD    12  /* the keyboard layout: C_KEYS_... (kept as "system.keyboard"; PS/2 and USB alike) */
#define SET_VOLUME      14  /* the sound's volume for every program, 0..100 ("system.volume", kernel/sound.c) */
#define SET_MUTE        15  /* 1 = no sound at all ("system.mute") */
#define C_KEYS_DE       0   /* German, QWERTZ */
#define C_KEYS_US       1   /* US English, QWERTY */
#define C_KEYS_COUNT    2

/* Window flags for SYS_WINDOW_NEW (in the upper bits of the width) */
#define WINDOW_RESIZABLE    0x10000
#define WINDOW_TRANSPARENT  0x20000  /* alpha in the image counts: glass shows through */
#define WINDOW_BACKGROUND   0x40000  /* desktop: full screen, always at the bottom, no frame */
#define WINDOW_PANEL        0x80000  /* taskbar etc.: no frame, always on top, placed with SYS_WINDOW_MOVE */
#define WINDOW_OVERLAY      0x100000 /* game overlays: no frame, over everything (even full screen), clicks go through; SYS_WINDOW_MOVE */
#define WINDOW_FULLSCREEN   0x200000 /* opens in full screen (a slide show, a game, a film). The system's way out stays: the mouse
                                        at the top shows the title bar with its buttons, Win shows the dock, F11 ends it.
                                        (A program outside /system/core that opens a panel as big as the screen gets this instead.) */

/* App icons (/apps/<name>/icon.rgba): C_ICON_SIZE x C_ICON_SIZE pixels, 0xAARRGGBB */
#define C_ICON_SIZE 128

/* Actions for SYS_WINDOW_ACTION */
#define WA_ACTIVATE     1   /* bring to front (and restore if minimized) */
#define WA_MINIMIZE     2
#define WA_CLOSE        3   /* asks the program to close (sends EV_CLOSE) */
#define WA_FULLSCREEN   4   /* only your own window: full screen on (EV_RESIZE follows) */
#define WA_WINDOWED     5   /* only your own window: full screen off */

/* Events */
#define EV_KEY          1   /* key = Unicode or K_..., mods */
#define EV_MOUSE_MOVE   2   /* x, y inside the window, buttons */
#define EV_MOUSE_DOWN   3
#define EV_MOUSE_UP     4
#define EV_CLOSE        5   /* close button pressed: program should quit */
#define EV_WHEEL        6   /* wheel = +1 (up) / -1 (down) */
#define EV_REDRAW       7   /* look changed (e.g. glass on/off): redraw */
#define EV_FOCUS        8   /* x = 1 gained, 0 lost */
#define EV_RESIZE       9   /* x, y = new width, height (get a new buffer!) */
#define EV_WINDOWS      10  /* (panels and background only) the window list changed */
#define EV_MENU         12  /* a menu item was chosen in the menu bar: x = its number (c_menu_set) */
#define EV_RIGHT_CLICK  11  /* right mouse button pressed: x, y inside the window (context menu) */
#define EV_DRAG_OVER    13  /* something from another program is carried over the window: x, y (x = C_MOUSE_GONE: it left) */
#define EV_DROP         14  /* ... and let go here: x, y. Read it (c_drag_get), do the work, answer (c_drag_accept) */
#define EV_DRAG_END     15  /* (to the program it came from) x = 1: it was taken, 0: not */
#define C_MOUSE_GONE    (-10000)  /* EV_MOUSE_MOVE (panels) and EV_DRAG_OVER: x and y = this when the mouse left the window */
#define C_DRAG_TEXT     1024      /* drag and drop: at most this much text ... */
#define C_DRAG_PICTURE  64        /* ... and a picture of at most 64 x 64 points */
#define EV_KEY_UP       16  /* a key was let go: key = the same value its EV_KEY had (for games: "held" = between EV_KEY and EV_KEY_UP).
                               Comes to the window that has the keyboard now; on EV_FOCUS x = 0, treat all keys as let go. */
#define EV_MODS         17  /* Shift, Ctrl or Alt was pressed or let go on its own: mods = what is held now */
/* Every mouse event (move, down, up, wheel, right click) has mods: MOD_SHIFT | MOD_CTRL | MOD_ALT */

#define MOD_SHIFT       1
#define MOD_CTRL        2
#define MOD_ALT         4

typedef struct {
    int type;
    int window;
    int x, y;
    int buttons;            /* bit 0 left, bit 1 right, bit 2 middle */
    int key;
    int mods;               /* MOD_SHIFT | MOD_CTRL | MOD_ALT */
    int wheel;
} CEvent;

/* Where the working memory goes (SYS_MEMINFO), in bytes */
typedef struct {
    unsigned long long total, free;
    unsigned long long programs;    /* the programs' own pages */
    unsigned long long files;       /* files kept in memory (the files' area) */
    unsigned long long shared;      /* pages several programs share (forks, files, libraries): counted once */
    unsigned long long zipped;      /* what programs did not touch for a while, packed: so much was packed ... */
    unsigned long long zipped_size; /* ... into so little */
    unsigned long long system;      /* the rest: the kernel, drivers, the screen's pictures */
} CMemInfo;

/* Network state (SYS_NET_INFO). Addresses: a.b.c.d = a<<24 | b<<16 | c<<8 | d */
typedef struct {
    int state;                  /* 0 no network card, 1 no cable, 2 getting an address, 3 connected */
    int wifi;                   /* 1 = the connection goes over WiFi (not a cable) */
    unsigned ip, mask, gateway, dns;
    unsigned char mac[6];
    char card[42];
    unsigned long long rx, tx;  /* packets received / sent */
    unsigned long long rx_bytes, tx_bytes;   /* bytes received / sent (with their headers) */
} CNetInfo;

/* WiFi for menus and Settings (SYS_WIFI 7 = status, 8 = networks, 9 = forget the saved network) */
typedef struct {
    char ssid[33];
    unsigned char secure;       /* 0 open, 1 password (WPA2), 2 cannot be joined (WPA3 only, ...) */
    unsigned char signal;       /* 0..100 */
    unsigned char channel;
} CWifiNet;
typedef struct {
    int card;                   /* 0 no WiFi card, 1 card off, 2 card on, 3 card broken (see why) */
    int state;                  /* 0 off, 1 ready, 2 looking, 3 connecting, 4 connected */
    int signal;                 /* 0..100 */
    char ssid[33];              /* the network it is in (or joining) */
    char saved[33];             /* the network Colibri joins by itself at start */
    int off;                    /* switched off by the user (does not join by itself) */
    char why[96];
} CWifiStatus;

/* Special keys (everything below is a Unicode character) */
enum {
    K_ESC = 0x100, K_ENTER, K_BACKSPACE, K_TAB, K_LEFT, K_RIGHT, K_UP, K_DOWN,
    K_DELETE, K_HOME, K_END, K_F1, K_F2, K_F3, K_F4, K_F5, K_F6, K_F7, K_F8, K_F9,
    K_F10, K_F11, K_F12, K_PAGE_UP, K_PAGE_DOWN
};
#define K_CAPTURE_BAR 0x1F1 /* sent to the capture bar (window -1): by Win+I (go away again), with MOD_CTRL: a program has a new question */
#define K_GAME_MENU 0x1F0   /* sent to the game menu by Win+G (window -1): show or hide yourself */

typedef struct {
    unsigned long long mem_total, mem_free;
    unsigned long long uptime_ms;
    int screen_w, screen_h;
    int processes;
    char cpu[49];
    char version[16];
} CSysInfo;

typedef struct {
    int pid;
    int state;              /* 1 running/ready, 2 waiting */
    unsigned long long memory;      /* bytes */
    unsigned long long cpu_ms;
    char name[32];
    int parent;             /* who started it (0 = the system) */
    int system;             /* 1 = part of Colibri (in /system, or a kernel task): ending it needs sudo */
    unsigned long long started_ms;  /* when it started (ms since switch-on) */
    char path[96];          /* the program file */
} CProcess;

/* One entry of SYS_WINDOWS */
/* The stick Colibri saves to (SYS_DISK_INFO) */
typedef struct {
    int found;                  /* a stick (USB disk) was found */
    int saving;                 /* FAT32 with a COLIBRI folder: changes are saved */
    int unsaved;                /* some changes are not on the stick yet */
    unsigned block, cluster;    /* bytes per block / per cluster */
    unsigned long long total, free;   /* bytes; free = ~0 if unknown */
} CDiskInfo;

/* the device manager (SYS_HARDWARE) */
enum { C_HW_DISPLAY = 1, C_HW_NETWORK, C_HW_WIFI, C_HW_USB, C_HW_INPUT, C_HW_STORAGE, C_HW_SOUND,
       C_HW_BLUETOOTH, C_HW_CAMERA, C_HW_OTHER, C_HW_SYSTEM };
enum { C_HW_WORKS = 1,      /* a driver runs it */
       C_HW_PARTLY,         /* works a little (e.g. picture without graphics driver) */
       C_HW_READY,          /* driver is there, not started yet */
       C_HW_PROBLEM,        /* driver is there, but it failed */
       C_HW_BLOCKED,        /* switched off on purpose */
       C_HW_NO_DRIVER,      /* Colibri has no driver for it yet */
       C_HW_NOT_NEEDED };   /* needs no driver */
typedef struct {
    int kind, state;
    int vendor, device;
    char where[16];         /* "PCI 00:14.0", "USB 3" */
    char name[48];
    char driver[64];
    char maker[24];         /* "Intel", "Realtek" ... ("" = not known): one list, kernel/hardware.c */
} CHwDevice;

/* sensors (SYS_HW_SENSORS): everything a PC measures about itself */
enum { C_SENSOR_TEMP = 1,   /* value in 1/10 degrees Celsius */
       C_SENSOR_BATTERY,    /* value in percent */
       C_SENSOR_FAN };      /* value in turns per minute */
typedef struct {
    int kind;
    int value;
    int hot;                /* temperature: from here it is too hot (1/10 degrees), 0 = unknown */
    char name[32];          /* "Processor" */
    char device[48];        /* "AMD Ryzen 5 7600X 6-Core Processor" */
} CHwSensor;

/* sound (SYS_SOUND). A stream is a file: write 16-bit samples (interleaved when 2 channels) at its rate;
   a full stream makes write wait. close plays what is left. All programs are mixed (kernel/sound.c). */
#define C_SOUND_INFO     0   /* (CSoundInfo *) */
#define C_SOUND_OPEN     1   /* (rate 4000..192000, channels 1 or 2) -> a file number to write to */
#define C_SOUND_ROOM     2   /* (fd) -> frames that can be written now without waiting */
#define C_SOUND_WAITING  3   /* (fd) -> frames written but not heard yet */
#define C_SOUND_PAUSE    4   /* (fd, 1 = pause / 0 = go on) */
#define C_SOUND_STOP     5   /* (fd) throw away what is not played yet */
#define C_SOUND_OUTPUTS  6   /* (text, size): every output, a line each: '*' (plays now) or ' ', the name -> how many */
#define C_SOUND_PICK     7   /* (name): that output plays from now on; "" = Colibri picks by itself */
#define C_SOUND_PICKED   8   /* (text, size): the picked output's name, "" = by itself */
enum { C_SOUND_NONE, C_SOUND_WAIT, C_SOUND_WORKS, C_SOUND_FAILED };
typedef struct {
    int state;                  /* C_SOUND_... */
    int volume, muted;          /* the same as SET_VOLUME / SET_MUTE */
    int playing;                /* programs playing right now */
    char card[64];              /* "Realtek ALC897" */
    char output[48];            /* "Speakers", "Headphones", "Line out", "HDMI / DisplayPort" */
    char why[96];               /* C_SOUND_NONE / FAILED: why not */
} CSoundInfo;

/* the battery (SYS_BATTERY); several batteries count as one */
enum { C_BATTERY_NONE,          /* this PC has none */
       C_BATTERY_DISCHARGING, C_BATTERY_CHARGING,
       C_BATTERY_FULL,          /* plugged in and full */
       C_BATTERY_IDLE,          /* plugged in, neither charging nor full (some laptops stop early) */
       C_BATTERY_WAIT,          /* there is one, but Colibri does not know it yet */
       C_BATTERY_FAILED };      /* there is one, but it cannot be read ("why") */
#define C_BATTERY_LOW 10        /* percent: from here on it is shown red, with a warning */
typedef struct {
    int state;
    int percent;                /* 0..100, -1 = unknown */
    int minutes;                /* until empty / until full, -1 = unknown */
    int mains;                  /* 1 = plugged in, 0 = not, -1 = unknown */
    int milliwatts;             /* what flows in or out right now, -1 = unknown */
    int health;                 /* what it holds today in percent of when it was new, -1 = unknown */
    int count;                  /* how many batteries */
    char name[48];              /* maker and model */
    char why[96];               /* C_BATTERY_FAILED: the reason */
} CBattery;

/* signing in from another computer (SYS_SSH) */
#define C_SSH_KEY_FILE   "/system/ssh/host.key"          /* this PC's own key: only the service reads it */
#define C_SSH_LIST_FILE  "/system/ssh/allowed.txt"       /* who may sign in: lines "user<tab>" C_SSH_KEY_TYPE "KEY note"; only the service writes it */
#define C_SSH_KEY_TYPE   "ssh-ed25519 "                  /* how a key's line starts (with the space) */
#define C_SSH_TYPE_LEN   ((int)sizeof(C_SSH_KEY_TYPE) - 1)
#define C_SSH_USER_KEY   "/documents/.ssh/id_ed25519"    /* the person's own secret key: only ssh and ssh-keygen read it (kernel/process.c) */
#define C_SSH_PRINT_FILE "/system/ssh/fingerprint.txt"   /* ... and what others see of it */
enum { C_SSH_INFO,              /* (CSsh *) */
       C_SSH_ON, C_SSH_OFF,     /* on needs sudo, off does not */
       C_SSH_NEW_CODE,          /* sudo: a code that lets one new computer in (5 minutes) */
       C_SSH_FORGET,            /* (key: the "AAAA..." part) this computer may no longer sign in as the signed-in user */
       C_SSH_CHECK_CODE };      /* (code, 6 digits) only the service: 0 right, -C_EACCES wrong, -C_ENOENT there is none */
typedef struct {
    int on, running;
    int code_seconds;           /* the code is good for so long, 0 = there is none */
    char code[8];
} CSsh;

/* graphics cards (SYS_GPU). The Nvidia driver works on its own: starting it returns at once
   (0, or -C_EBUSY while it works); C_GPU_STATE says how it is, C_GPU_REPORT what it said so far. */
enum { C_GPU_LIST,              /* -> length of the text: the cards in this PC */
       C_GPU_NVIDIA,            /* sudo: recognise the card */
       C_GPU_NVIDIA_START,      /* sudo: ... and start it */
       C_GPU_NVIDIA_SCREENS,    /* sudo: ... and list the screens on it */
       C_GPU_NVIDIA_HANG,       /* sudo: test the driver's watchdog */
       C_GPU_NVIDIA_CRASH,      /* sudo: test the driver's safety net */
       C_GPU_REPORT,            /* -> length of the text: the driver's report, it only ever grows until the next start */
       C_GPU_STATE,             /* -> C_GPU_IDLE, _WORKING or _OFF */
       C_GPU_NVIDIA_SHOW,       /* sudo: ... and show the picture through the card (stage 3b) */
       C_GPU_GLASS };           /* sudo, text = a CGpuGlass: the glass helper program (system/gpu-glass) */           /* -> C_GPU_IDLE, _WORKING or _OFF */
enum { C_GPU_IDLE, C_GPU_WORKING, C_GPU_OFF };

/* Glass on the graphics card: a helper program draws the frosted glass there. It hands the kernel a piece of
   memory the card can reach (and the processor, cached): the screen is drawn in it from then on, and the last
   page is a mailbox (CGlassMail) through which the screen's core asks for glass. It ends: back on the processor.
     buffer 0           -> the kernel says width, height and how many bytes it wants (bytes, screen_bytes)
     buffer, bytes      -> drawn there from now on (every page there, one piece of real memory)
     buffer, bytes 0    -> back on the processor (also when the program ends) */
typedef struct CGpuGlass {
    unsigned long long buffer, bytes;
    unsigned int width, height;                 /* the screen, real pixels */
    unsigned int screen_bytes;                  /* the picture (whole pages); the mailbox follows it */
    unsigned int reserved;
} CGpuGlass;
/* The mailbox. The kernel writes job and then seq; the helper does it and sets done = seq (failed: it could not).
   awake: the helper looks all the time now (else the kernel draws on the processor and sets wanted). */
typedef struct {
    volatile unsigned int awake, wanted, seq, done, failed, cancel;
    volatile unsigned int alive;                /* the helper counts while it looks */
    unsigned int reserved;
    int job[24];                                /* x y w h r, rx ry rw rh, ex ey ew eh, sw sh gs lg, pw k tint */
} CGlassMail;      /* off: it hung or crashed, only a restart of the PC helps */

/* the line below a bar while a drive is being written (the kernel's work_screen and the setup) */
#define C_TEXT_KEEP_ON "Please do not switch off the PC or pull out the stick."

/* a newer Colibri on a stick (SYS_UPDATE) */
enum { C_UPDATE_NO_STICK,       /* no stick with a Colibri on it (or an old one, from before there were updates) */
       C_UPDATE_NOT_NEWER,      /* there is one, but it is not newer */
       C_UPDATE_READY };
typedef struct {
    int state;                  /* C_UPDATE_... */
    int from_stick;             /* Colibri runs from a USB stick right now (else from a built-in drive) */
    int inside;                 /* the one to update is on a built-in drive, not the Colibri running now */
    char old_version[24];       /* "" = from before there were updates */
    char new_version[24];
    char drive[48];             /* what is updated: "Crucial T500" */
    char error[120];            /* why it did not work */
} CUpdate;

/* Starting a command (SYS_SPAWN_EX). fd_in/out/err: files of the starter that
   become the command's 0, 1, 2 (-1: none -- reading gives nothing, writing
   goes to the system log). */
enum { C_SPAWN_SUDO = 1,                /* the starter's sudo goes along (only while it has it) */
       C_SPAWN_CONFINED = 2,            /* it may only compute, read (the files right in "cwd" when that is given, the
                                           fonts, and what lies next to the program) and use the files it was given: no
                                           writing, no windows, no network, no settings, no sudo, not a word in the
                                           system log. Other programs: only the system's commands (/system/bin, e.g. the
                                           file reader), three at a time, confined like itself in its folder; they may start
                                           none and make no shared memory. It ends when its starter ends. For code that reads files from strangers. */
       C_SPAWN_FOLDERS = 4,             /* ... also what is in the folders inside "cwd" */
       C_SPAWN_FILES_HERE = 8,          /* (only the kernel: "cwd" was given) */
       C_SPAWN_STARTED_CONFINED = 16 }; /* (only the kernel: a confined program started it; it may start nothing) */
typedef struct {
    const char *path;
    const char *const *argv;
    int argc;
    int fd_in, fd_out, fd_err;
    int flags;
    const char *cwd;                    /* 0 = the starter's folder */
    int memory_mb;                      /* C_SPAWN_CONFINED: at most so much memory (0 = 256) */
} CSpawn;

/* Users (kernel/users.c). Rights: */
enum { C_RIGHT_SUDO = 1,                /* may use sudo: apps, system, users */
       C_RIGHT_LOGIN = 2 };             /* may sign in (off = account switched off) */
typedef struct {
    char name[32];
    unsigned rights;
    int has_password;
    int current;                        /* 1 = signed in now */
    int reserved;
} CUser;

typedef struct {
    int id, pid;
    int x, y, w, h;
    int minimized, focused;
    char title[48];
    char app[32];           /* app folder name, e.g. "calculator" ("" if unknown) */
} CWindowInfo;

/* SYS_PING: who answered (traceroute) */
typedef struct {
    unsigned from;      /* the computer or router that answered */
    int kind;           /* 0 = the computer itself, 11 = a router on the way, 3 = a router that cannot go on */
} CPingResult;

/* SYS_CORES: the processor's cores */
typedef struct {
    int online;             /* cores running */
    int active;             /* of those, how many work right now (power saving lets the others sleep) */
    int mine;               /* cores the calling program has to itself */
    int multicore;          /* 0 = several cores switched off (sudo cores on) */
    struct {
        int load;           /* % busy over the last second */
        int pid;            /* the program running there right now (0 = nothing / the kernel) */
        int owner;          /* a program that has this core to itself (0 = shared) */
        int reserved_;
    } core[64];
} CCoreInfo;

/* Seeing the screen (SYS_CAPTURE, kernel/capture.c). Every program may ask; the person at the PC
   decides each time, and which part of the screen it is. The menu bar shows it as long as it runs.
   The lock screen is never in the picture. */
typedef struct { int x, y, w, h; } CRect;
enum { C_CAP_ASK,               /* (what for: text) -> handle */
       C_CAP_STATE,             /* (handle, CCapture *) */
       C_CAP_FRAME,             /* (handle, CCapture *): what changed since the last one -> pixels, changed, n */
       C_CAP_END,               /* (handle) */
       C_CAP_ANSWER,            /* (handle, CCapture *: area; w = 0: no) only /system/core/capture, where the person decides;
                                   handle 0: the bar is closed, this program only goes on recording */
       C_CAP_LIST,              /* (0, CCaptureUse[C_CAPTURES]) -> how many see the screen now or ask for it */
       C_CAP_STOP,              /* (handle) the person ends it (menu bar) */
       C_CAP_AREA };            /* (handle, CCapture *: area) the program looks at a part only, from now on */
enum { C_CAPTURE_ASKING, C_CAPTURE_ON, C_CAPTURE_REFUSED, C_CAPTURE_ENDED };
#define C_CAPTURES      4       /* at the same time, on the whole PC */
#define C_CAPTURE_RECTS 16
typedef struct {
    int state;                  /* C_CAPTURE_... */
    CRect area;                 /* the part of the screen, in points */
    int w, h;                   /* its size in real pixels (even numbers) */
    int paused;                 /* the screen is locked: the picture stands still */
    int mouse_x, mouse_y;       /* in the picture's pixels; -1 = outside or hidden (the pointer is not in the picture) */
    unsigned int *pixels;       /* C_CAP_FRAME: w * h pixels of yours; only what changed is written */
    int all;                    /* C_CAP_FRAME: 1 = the whole picture, not only the changes */
    int n;                      /* ... so many parts changed: */
    CRect changed[C_CAPTURE_RECTS];      /* in pixels */
} CCapture;
typedef struct { int handle, pid, state, seconds; char program[32], what[48]; CRect area; } CCaptureUse;   /* area: what it sees (points) */
