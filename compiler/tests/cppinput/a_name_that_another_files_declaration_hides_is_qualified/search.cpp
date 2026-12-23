// cppinput: a type, a variable or a function that a namespace has in a file that the one with the use does not read is not
// there in C++, which finds the outer namespace's, and kpp's hid that one, silently where the code fits both: the use is
// written with the namespace that C++ finds it in. (ceres' line_search_direction.h, whose source file has a class LBFGS in
// ceres::internal, says `LineSearchDirectionType type{LBFGS};` for ceres' enumerator.)
#include "search.h"
namespace geo::shapes
{
class Round
{
public:
  int value() const { return 50; }
};
int found(const Search& search) { return (search.kind == geo::Round ? 1000 : 0) + Round().value(); }
}
