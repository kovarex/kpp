// cppinput: a C++ conversion whose system headers' file (system-macros-PLATFORM.txt) has an error fails with it, as a
// C library's does. It went on without the file: no system header defined a macro, and each #if of one answered as
// if it were undefined, here the branch whose main returns 1.
#include <fakelib/version.h>

#ifdef FAKELIB_VERSION
int main() { return 0; }
#else
int main() { return 1; }
#endif
