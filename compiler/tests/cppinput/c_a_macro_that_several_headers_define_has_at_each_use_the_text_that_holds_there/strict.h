#ifndef STRICT_H
#define STRICT_H
/* Another library's, which takes the names over. */
#undef LIMIT
#define LIMIT 6
#undef TITLE
#define TITLE "second"
#undef GRADE
#define GRADE(x) ((x) ? 10 : 20)
static int limitOfStrict(void) { return LIMIT; }
#endif
