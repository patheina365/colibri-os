/* CountBird's formulas on the Mac (apps/countbird/formula.c): sums, errors (#DIV/0!, #CIRC!, #NAME?),
   text results, other sheets, COUNTIF/SUMIF, dates, and how numbers are shown -- without the window.
   clang -I tests/host -I apps/countbird tests/host/countbird_test.c apps/countbird/formula.c sdk/lib/region.c -lm && /tmp/countbird */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "countbird.h"
#include "check.h"

/* what region.c (c_days) asks the rest of the SDK */
const char *c_tr(const char *s) { return s; }
int c_pref_text(const char *key, char *out, int size) { (void)key; (void)out; (void)size; return -1; }
int c_pref_set_text(const char *key, const char *text) { (void)key; (void)text; return 0; }
int c_pref_set_int(const char *key, int type, long long v) { (void)key; (void)type; (void)v; return 0; }

static Sheet *add_sheet(const char *name) {
    Sheet *s = calloc(1, sizeof(Sheet));
    snprintf(s->name, sizeof(s->name), "%s", name);
    sheets[nsheets++] = s;
    return s;
}

/* "B2" -> its cell */
static int at(const char *ref) { return (atoi(ref + 1) - 1) * COLS + (ref[0] - 'A'); }

static void put(Sheet *s, const char *ref, const char *text) {
    int i = at(ref);
    free(s->cell[i]);
    s->cell[i] = text ? strdup(text) : 0;
}

static double num_of(const char *ref) { bind_data(S); return val[at(ref)]; }
static int kind_of(const char *ref) { bind_data(S); return kind[at(ref)]; }
static int err_of(const char *ref) { bind_data(S); return kind[at(ref)] == V_ERR ? err[at(ref)] : E_NONE; }
static int near(double a, double b) { return fabs(a - b) < 1e-9; }

static void number(const char *what, const char *ref, double want) {
    char t[200];
    snprintf(t, sizeof(t), "%s (got %g, kind %d, error %d)", what, num_of(ref), kind_of(ref), err_of(ref));
    must(t, kind_of(ref) == V_NUM && near(num_of(ref), want));
}

static void error(const char *what, const char *ref, int e) {
    char t[200];
    snprintf(t, sizeof(t), "%s (got error %d)", what, err_of(ref));
    must(t, err_of(ref) == e);
}

static void shown(const char *what, double v, int f, const char *want) {
    char out[64], t[200];
    format_number(v, f, out);
    snprintf(t, sizeof(t), "%s: \"%s\"", what, out);
    must(t, !strcmp(out, want));
}

int main(void) {
    Sheet *jan;
    const char *text = 0;
    int e = 0;
    double v, p;
    int pct;
    CHECKS_START();
    S = add_sheet("Sheet1");
    jan = add_sheet("January");
    bind_data(S);

    put(S, "A1", "1"); put(S, "A2", "2"); put(S, "A3", "3"); put(S, "A4", "4");
    put(S, "B1", "=SUM(A1:A4)*2");
    put(S, "B2", "=AVERAGE(A1:A4)");
    put(S, "B3", "=MAX(A1:A4)-MIN(A1:A4)");
    put(S, "B4", "=2^3+10%");
    put(S, "B5", "=(1+2)*3");
    put(S, "B6", "=ROUND(2/3,2)");
    put(S, "B7", "=A1/0");
    put(S, "B8", "=FOO(1)");
    put(S, "B9", "=1+");
    put(S, "C1", "=C2");                                   /* goes round in a circle */
    put(S, "C2", "=C1");
    put(S, "C3", "=C1+1");                                 /* uses a cell in the circle */
    put(S, "C4", "=SQRT(-1)");
    put(S, "D1", "=IF(A4>3,\"big\",\"small\")");
    put(S, "D2", "=\"Hello\"");
    put(S, "D3", "Food"); put(S, "D4", "Rent"); put(S, "D5", "Food");
    put(S, "E3", "12"); put(S, "E4", "500"); put(S, "E5", "30");
    put(S, "F1", "=COUNTIF(D3:D5,\"Food\")");
    put(S, "F2", "=SUMIF(D3:D5,\"Food\",E3:E5)");
    put(S, "F3", "=COUNTIF(E3:E5,\">100\")");
    put(S, "F4", "=January!B10*2");
    put(S, "F5", "=Nowhere!B10");
    put(S, "F6", "=SUM(A1:A4)+\"x\"");
    put(S, "F7", "=COUNT(A1:A4,D3)");
    put(S, "F8", "=DAY(DATE(2026,12,24))+MONTH(DATE(2026,12,24))");
    put(jan, "B10", "7");
    recalc();

    number("SUM(A1:A4)*2", "B1", 20);
    number("AVERAGE", "B2", 2.5);
    number("MAX-MIN", "B3", 3);
    number("2^3+10%", "B4", 8.1);
    number("brackets first", "B5", 9);
    number("ROUND(2/3,2)", "B6", 0.67);
    error("A1/0 is #DIV/0!", "B7", E_DIV);
    error("an unknown function is #NAME?", "B8", E_NAME);
    error("=1+ is #ERROR!", "B9", E_SYNTAX);
    error("C1 -> C2 -> C1 is #CIRC!", "C1", E_CIRC);
    must("a cell using the circle gets an error too", err_of("C3") != E_NONE);
    error("SQRT(-1) is #NUM!", "C4", E_NUM);
    bind_data(S);
    must("IF gives text", kind_of("D1") == V_TEXT && !strcmp(cell_text(at("D1")), "big"));
    must("a text formula", kind_of("D2") == V_TEXT && !strcmp(cell_text(at("D2")), "Hello"));
    number("COUNTIF \"Food\"", "F1", 2);
    number("SUMIF \"Food\"", "F2", 42);
    number("COUNTIF \">100\"", "F3", 1);
    number("another sheet: January!B10*2", "F4", 14);
    error("a sheet that is not there is #REF!", "F5", E_REF);
    error("a number plus text is #VALUE!", "F6", E_VALUE);
    number("COUNT counts only numbers", "F7", 4);
    number("dates: DAY+MONTH of 24.12.2026", "F8", 36);

    put(S, "A1", "11");                                    /* a change: worked out again */
    recalc();
    number("after A1 = 11", "B1", 40);

    bind_data(S);
    v = formula_value("=A2*A3", &e, &text);
    must("formula_value: a number", !e && !text && near(v, 6));
    v = formula_value("=A2/0", &e, &text);
    must("formula_value: its error", e == E_DIV);
    formula_value("=IF(1,\"yes\",\"no\")", &e, &text);
    must("formula_value: text", !e && text && !strcmp(text, "yes"));

    must("\"15%\" is 0.15", parse_number("15%", &p, &pct) && near(p, 0.15) && pct);
    must("\"-3.5\"", parse_number("-3.5", &p, &pct) && near(p, -3.5));
    must("\"abc\" is no number", !parse_number("abc", &p, &pct));
    shown("general", 2.5, F_GENERAL, "2.5");
    shown("general, no -0", -0.0, F_GENERAL, "0");
    shown("very big", 1.5e20, F_GENERAL, "1.5E+20");
    shown("fixed", 3, F_FIXED, "3.00");
    shown("thousands", 1234567.891, F_THOUSANDS, "1,234,567.89");
    shown("percent", 0.155, F_PERCENT, "15.5%");
    shown("euro", 1234.5, F_CURRENCY, "1,234.50 \xE2\x82\xAC");
    shown("dollar, minus", -3, F_DOLLAR, "-$3.00");
    shown("a date", date_serial(2026, 12, 24), F_DATE, "24.12.2026");
    shown("DATE rolls on: 40 January", date_serial(2026, 1, 40), F_DATE, "09.02.2026");
    shown("DATE rolls on: month 13", date_serial(2026, 13, 1), F_DATE, "01.01.2027");
    {
        int y, m, d;
        serial_date(46368, &y, &m, &d);
        must("day 46368 is 12 Dec 2026", y == 2026 && m == 12 && d == 12);
    }
    return checks_done();
}
