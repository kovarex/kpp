#pragma once
// The first library's: a number, a text, a function-like macro with another name for it, and one whose text names two.
#define LIMIT 4
#define TITLE "first"
#define GRADE(x) ((x) ? 1 : 2)
#define RATING GRADE
#define TOTAL (LIMIT * GRADE(0))
inline int limitOfChecks() { return LIMIT; }
inline int gradeOfChecks(int x) { return GRADE(x); }
