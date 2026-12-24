// A name that a source file's removed using-directive finds before `::` is written qualified by the directive's
// namespace where that namespace declares it as a type through a function-like macro its own text defines and uses, as
// a type written out there is: a static member function (`Vec3d::Zero()`, also in parentheses) and a nested type
// (`Vec2i::It`, in a `for`'s declaration too). Blender's intern/slim says `MatrixXd::Zero(...)` and
// `VectorXi::InnerIterator` after `using namespace Eigen;` in namespace slim, where Eigen's Matrix.h makes both through
// EIGEN_MAKE_TYPEDEFS: the converter qualified them as types (`Eigen::MatrixXd a`) but left them bare before `::`, where
// it asked the parse's list of the program's type names, which a macro's declarations are not in: "'VectorXi' is not
// declared" (and "'MatrixXd' is private to IK_Math.kpp", whose private using-declaration was the one bare MatrixXd).
#include "vectors.h"

namespace slim {
using namespace ei;

double total()
{
  Vec3d zero = Vec3d::Zero();
  Vec3d twos = (Vec3d::Filled(2.0));
  int steps = 0;
  for (Vec2i::It it{0}; it.i < 3; ++it.i)
    ++steps;
  Vec2i::It last{4};
  return zero.sum() + twos.sum() + steps + last.i + Vec2i::Filled(5).sum();
}
}  // namespace slim

int main()
{
  return slim::total() == 0 + 6 + 3 + 4 + 10 ? 0 : 1;
}
