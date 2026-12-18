/* Exact decimal digits of doubles, and doubles from decimal digits (sdk/lib/decimal.c): printf and strtod */
#pragma once
/* the digits of v > 0 without leading or trailing zeros: v = 0.DIGITS * 10^point. -> how many (at most max) */
int decimal_digits(double v, char *digits, int max, int *point);
/* the double nearest to 0.DIGITS * 10^point (n digits, sticky: more that are not all 0 come after them);
   guess: a value near it, to start from */
double decimal_double(const char *digits, int n, int point, int sticky, long double guess);
