/* Colibri SDK -- inside of the windows that wait until the user is done (Open, Save,
   quick look), shared between dialog.c and view.c only: while such a window is open,
   the app's own window gets no clicks or keys; its other events wait for later. */
#pragma once
void c_dialog_begin(void);
void c_dialog_end(void);
int c_dialog_open(void);                                    /* one is open already (they do not nest) */
int c_dialog_event(CWindow *w, CEvent *e, int timeout_ms);  /* like c_event, but only what is for window w */
