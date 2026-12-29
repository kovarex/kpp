#ifndef CHECKS_H
#define CHECKS_H
/* The first library's: a number, a text and a function-like macro. */
#define LIMIT 4
#define TITLE "first"
#define GRADE(x) ((x) ? 1 : 2)
static int limitOfChecks(void) { return LIMIT; }
#endif
