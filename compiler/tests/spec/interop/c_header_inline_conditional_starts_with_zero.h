// A null pointer written 0 first in ?:, as C has it, in another ?: too
static inline char* pick(int empty, int small, char* p) { return empty ? 0 : (small ? 0 : p); }
static inline char* first(int empty, char* p) { return empty ? 0 : p; }
