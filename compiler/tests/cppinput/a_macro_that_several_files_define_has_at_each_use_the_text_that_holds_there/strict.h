#pragma once
// Another library's, which takes the names over.
#undef LIMIT
#define LIMIT 6
#undef TITLE
#define TITLE "second"
#undef GRADE
#define GRADE(x) ((x) ? 10 : 20)
inline int limitOfStrict() { return LIMIT; }
inline int gradeOfStrict(int x) { return GRADE(x); }
