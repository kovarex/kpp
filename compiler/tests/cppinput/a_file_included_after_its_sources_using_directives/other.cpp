// (another translation unit's class and function of the same names, which tool.cpp never reads)
struct Box { int size = 50; };
int scale(int v) { return v * 1000; }
int other() { return Box().size * 14 + scale(0); }
