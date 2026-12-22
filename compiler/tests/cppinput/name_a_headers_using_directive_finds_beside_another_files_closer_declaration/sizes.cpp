// Names of app that no file reading ast.h declares either
#include "kinds.h"

namespace app {
enum Size { Word = 4, Number = 8 };
int id = 9;

int sizes() { return Number + id + kind(); }
}  // namespace app
