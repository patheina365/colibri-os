/* The stream itself: screen -> video -> the connection, and how much of it.

   The viewer (tools/colibri_viewer.py) starts this app through ssh, so what we write to 1
   arrives there, encrypted, and what it says comes in at 0.

   To the viewer: the line "COLIBRI-STREAM 1", then packets: length (4 bytes, high one first,
   counts the rest), kind (1 byte), data. Numbers have the high byte first.
     's' state: "asking", "on WIDTH HEIGHT", "locked", "refused", "ended", "error WHY"
     'v' a picture: its number (4), 1 = stands alone (1), H.264 (Annex B)
     'm' the pointer: x, y (2 each, in the picture's pixels; -1 = not there). It is not in the picture
     'i' every second, also as a sign of life: quality (1), delay in ms (2; -1 = not known)
   From the viewer, lines:
     "a N" picture N is on its screen          "k" a picture that stands alone, please (and forget the ones before)
     "g" go: somebody watches   "p" pause      "." every second: still here */
#pragma once

#define STREAM_QUALITY_MIN 20

typedef struct {
    int state;                  /* C_CAPTURE_... */
    int locked, watched;        /* the PC is locked; somebody looks at it */
    int w, h;
    int fps, delay, quality;    /* in the last second; delay: until a picture is seen over there (ms, -1 = not known) */
    long long rate;             /* bytes a second */
} StreamInfo;

void stream_start(const char *to, int quality);     /* the person at the PC is asked as soon as somebody is there */
int stream_step(void);          /* does what is to do now -> ms until it wants to be called again, < 0 = it is over */
void stream_quality(int most);  /* 1..100: not better than this (it goes lower by itself when the line is slow) */
void stream_pause(int on);
void stream_end(void);          /* tells the viewer, waits a moment for that */
extern StreamInfo stream;
