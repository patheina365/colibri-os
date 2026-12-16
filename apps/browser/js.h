/* Browser -- JavaScript (js.c): QuickJS-ng with a small DOM on top of our document tree.

   One JsPage per page that has scripts. The UI calls js_tick() often; it loads and runs
   the page's scripts in order, then timers, animation frames and fetch()/XMLHttpRequest.
   Every call into JavaScript has a time limit, so a bad script cannot freeze the browser;
   an error in a script is written to the log and the page stays as it is. */
#pragma once
#include "browser.h"

typedef struct JsPage JsPage;

int js_page_has_scripts(Document *d);            /* worth starting JavaScript? */
JsPage *js_page_new(Document *d, const char *url);
void js_page_free(JsPage *p);

/* what the page looks like on screen now (innerWidth, scrollY, getBoundingClientRect) */
void js_set_view(JsPage *p, int w, int h, int scroll);

/* runs what is due; returns ms until it wants to run again (-1 = only on events) */
int js_tick(JsPage *p);

/* a user event on target ("click", "input", "change", "submit", "focus", ...); 1 = the page
   called preventDefault() (the browser then does not follow the link / send the form) */
int js_event(JsPage *p, Node *target, const char *type);

/* a javascript: link */
void js_run_url(JsPage *p, const char *url);

/* what scripts changed since the last call */
enum { JS_CH_DOM = 1, JS_CH_TITLE = 2, JS_CH_URL = 4 };
int js_take_changes(JsPage *p);
const char *js_url(JsPage *p);                   /* history.pushState / replaceState */
int js_take_nav(JsPage *p, char *url, int max);  /* location.href = ...: 1 navigate, 2 replace */
Node *js_take_submit(JsPage *p);                 /* form.submit() */
int js_take_scroll(JsPage *p, int *y);           /* window.scrollTo() */

/* scripts that ask for sizes (offsetWidth, getComputedStyle, ...) after changing the page need a fresh
   layout right away: fn(arg) must style and lay out the page again. js_layout_done(): the UI laid it out itself. */
void js_set_layout_hook(JsPage *p, void (*fn)(void *arg), void *arg);
void js_layout_done(JsPage *p);
