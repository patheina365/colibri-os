/* Colibri SDK -- inside: how a program and the file reader (/system/bin/open, reader/) talk.

   The program starts the reader confined (it may read only the file's folder) with two pipes and shared
   memory as its 0, 1 and 2. For each question it puts the bytes it asks about (if any) into the shared
   memory and sends a ReadAsk, the name and the question through the pipe; the reader puts its answer into
   the shared memory and sends a ReadAnswer. The memory only grows: whoever needs more makes it bigger
   (ftruncate) and says how big it is now (room). */
#pragma once
#include <stdint.h>
#include <stddef.h>

#define READ_MAGIC 0x31444552u                  /* "RED1" */
#define READ_MOST ((uint64_t)768 << 20)         /* the longest question or answer */
#define READ_TEXT_MOST 1024                     /* the longest name or question */
#define READ_IDLE_MS 30000                      /* a reader nobody asks for so long ends ... */
#define READ_IDLE_EXIT 3                        /* ... with this code; the next question starts a new one (64 programs at most can run) */
typedef struct { uint32_t magic, name_n, question_n, reserved; uint64_t data_n, room; } ReadAsk;
typedef struct { uint32_t magic; int32_t status; uint64_t size, room; } ReadAnswer;    /* status 0 = yes, else the answer is why not */
typedef struct { uint32_t magic, w, h, alpha; } ReadPicture;                           /* then w * h pixels */
#define READ_PICTURE_MAGIC 0x31434950u          /* "PIC1" */

/* a question to the reader that every program shares (it has no file of its own: the bytes go with the
   question) */
void *read_common(const char *question, const void *data, size_t n, const char *name, size_t *out_n, char *why, int max);
/* In the reader itself (and in the tests on the Mac) every question is answered right there, in the same program */
extern void *(*read_here)(const char *path, int how, const char *question, const void *data, size_t n, const char *name, size_t *out_n, char *why, int max);
