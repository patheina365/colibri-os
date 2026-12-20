/* Colibri SDK -- Undo and Redo by whole copies of a document (PageBird, PowerBird; see CUndo in colibri.h).
   The app says how to take a copy, put one back and throw one away; this keeps the two stacks. */
#include <string.h>
#include "colibri.h"

static void undo_stack_push(CUndo *u, void **stack, int *n, void *copy) {
    if (!copy) return;
    if (*n == C_UNDO_MAX) {
        u->drop(stack[0]);
        memmove(stack, stack + 1, (C_UNDO_MAX - 1) * sizeof(void *));
        (*n)--;
    }
    stack[(*n)++] = copy;
}

void c_undo_push(CUndo *u, int kind) {
    if (kind && kind == u->last_kind && u->joins < 40) { u->joins++; return; }
    while (u->nredo) u->drop(u->redo[--u->nredo]);
    undo_stack_push(u, u->undo, &u->nundo, u->take());
    u->last_kind = kind;
    u->joins = 0;
}

void c_undo_break(CUndo *u) { u->last_kind = 0; }

int c_undo(CUndo *u) {
    if (!u->nundo) return 0;
    undo_stack_push(u, u->redo, &u->nredo, u->take());
    u->restore(u->undo[--u->nundo]);
    u->last_kind = 0;
    return 1;
}

int c_redo(CUndo *u) {
    if (!u->nredo) return 0;
    undo_stack_push(u, u->undo, &u->nundo, u->take());
    u->restore(u->redo[--u->nredo]);
    u->last_kind = 0;
    return 1;
}

void c_undo_reset(CUndo *u) {
    while (u->nundo) u->drop(u->undo[--u->nundo]);
    while (u->nredo) u->drop(u->redo[--u->nredo]);
    u->last_kind = 0;
}
