// cppinput: a use of a name in no function's body that takes a using-directive's functions beside the file's own, where
// another use stands before the directive and takes the file's alone: no using-declaration can say both, which the
// whole file sees.
#include <cstdio>

namespace lib { int pick(double) { return 2; } }
int pick(int) { return 1; }
int before() { return pick(1.5); }

using namespace lib;
int global = pick(1.5);

int main() { return before() == 1 && global == 2 ? 0 : 1; }
