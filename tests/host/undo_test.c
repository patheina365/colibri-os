/* Undo and Redo (sdk/lib/undo.c): steps, typing joined into one step, Redo thrown away by a new change,
   at most 64 steps back -- on a "document" that is one number.
   clang -I tests/host tests/host/undo_test.c sdk/lib/undo.c && /tmp/undo */
#include <stdio.h>
#include <stdlib.h>
#include "colibri.h"
#include "check.h"

static int doc, copies;                         /* the document; copies alive (none may be lost) */
static void *take(void) { int *c = malloc(sizeof(int)); *c = doc; copies++; return c; }
static void put_back(void *c) { doc = *(int *)c; free(c); copies--; }
static void drop(void *c) { free(c); copies--; }

static CUndo u = {take, put_back, drop};

static void change(int kind, int to) { c_undo_push(&u, kind); doc = to; }

int main(void) {
    CHECKS_START();
    must("nothing to undo at first", !c_undo(&u) && !c_redo(&u));
    change(0, 1); change(0, 2); change(0, 3);
    must("undo goes back", c_undo(&u) && doc == 2);
    must("again", c_undo(&u) && doc == 1);
    must("redo goes forward", c_redo(&u) && doc == 2);
    change(0, 10);
    must("a new change throws Redo away", !c_redo(&u) && doc == 10);
    must("and undo still works", c_undo(&u) && doc == 2);
    c_undo_reset(&u);
    must("reset: nothing left", !c_undo(&u) && !c_redo(&u) && copies == 0);
    doc = 0;
    change(7, 1); change(7, 2); change(7, 3);              /* typing: one step */
    must("typing is one step", c_undo(&u) && doc == 0 && !c_undo(&u));
    c_redo(&u);
    change(7, 4); c_undo_break(&u); change(7, 5);
    must("a break makes a new step", c_undo(&u) && doc == 4);
    c_undo_reset(&u);
    for (int i = 1; i <= 100; i++) change(0, i);
    {
        int n = 0;
        while (c_undo(&u)) n++;
        must("at most 64 steps back", n == C_UNDO_MAX && doc == 100 - C_UNDO_MAX);
    }
    c_undo_reset(&u);
    must("no copy lost", copies == 0);
    return checks_done();
}
