// cppinput: `using namespace physics;` of a header that only physics.cpp reads brings physics::Length beside units.h's global
// Length. All files are read at once here, so the name stood for two types in units.cpp too, where C++ finds one, and
// rounded(Length)'s declaration stayed beside its definition.
#include "units.h"
namespace physics { int run(); }
int main() { return rounded(Length{1600}) == 2 && rounded(2.4) == 2 && physics::run() == 5 ? 0 : 1; }
