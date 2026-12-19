/* Wayland -- between the compositor (wayland.c) and the window manager for X11 programs (xwm.c) */
#ifndef WAYLAND_H
#define WAYLAND_H

/* wayland.c */
void wl_say(const char *text);                                             /* into the system log */
void wl_xwindow_title(unsigned surface, const char *title);                /* an X11 window's title (new or changed) */
void wl_xwindow_paired(unsigned surface, unsigned win, const char *title); /* this picture of Xwayland's is that X11 window */

/* xwm.c */
int xwm_start(void);                    /* Xwayland has connected: be its window manager; the connection, or -1 */
int xwm_fd(void);
int xwm_wants_out(void);
void xwm_read(void);
void xwm_write(void);
void xwm_close(unsigned win);           /* the ✕ was pressed */
void xwm_focus(unsigned win);           /* it has the keyboard now */
unsigned xwm_window_of(unsigned surface, char *title, int max);    /* (a picture that came before its pairing) */

#endif
