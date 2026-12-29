// cppinput: a header is converted once: where C++ reads another file's macro in its code with one text in one source file
// and with another one in the next, the conversion fails and names both (until 2026-12-29 the first header's text in both).
#include "defaults.h"
#include "large.h"
#include "scaled.h"

int small(int x);

int main() { return scaled(1) == 5 && small(1) == 2 ? 0 : 1; }
