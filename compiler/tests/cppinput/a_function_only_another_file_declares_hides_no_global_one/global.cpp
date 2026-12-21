#include "lib.h"
const char* nameOf(lib::Kind kind) { return kind == lib::Kind::Small ? "small" : "large"; }
int widthOf(int value) { return value + 1; }
int depthOf(int value) { return value + 2; }
int sizeOf(int value) { return value + 4; }
