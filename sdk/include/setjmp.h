#pragma once
typedef long jmp_buf[8];
int setjmp(jmp_buf);
_Noreturn void longjmp(jmp_buf, int);
