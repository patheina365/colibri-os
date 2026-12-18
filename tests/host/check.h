/* What every host test uses to check: one line per check ("ok" or "FAILED"), and at the end how many
   failed. A test's main ends with "return checks_done();" (0 = all passed: tests/host/run_all.py). */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, checks_bad;
static int quiet = 1;                   /* only failures are shown (CHECKS_LOUD=1: every check) */

static void must(const char *what, int ok) {
    checks++;
    if (!ok) checks_bad++;
    if (!ok || !quiet) printf("%s  %s\n", ok ? "ok    " : "FAILED", what);
}
static void must_int(const char *what, long long got, long long want) {
    char t[300];
    snprintf(t, sizeof(t), "%s: %lld (should be %lld)", what, got, want);
    must(t, got == want);
}
static void must_str(const char *what, const char *got, const char *want) {
    char t[400];
    snprintf(t, sizeof(t), "%s: \"%s\" (should be \"%s\")", what, got ? got : "(none)", want);
    must(t, got && !strcmp(got, want));
}
static int checks_done(void) {
    printf("%d checks, %d failed\n", checks, checks_bad);
    return checks_bad != 0;
}
#define CHECKS_START() do { const char *l = getenv("CHECKS_LOUD"); quiet = !(l && *l == '1'); } while (0)
