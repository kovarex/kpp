#include "library/library.h"

int other() { return library::twice(20) + library::Box<int>(2).value; }
