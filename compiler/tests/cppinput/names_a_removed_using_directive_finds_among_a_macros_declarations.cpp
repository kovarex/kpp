// A name that a source file's using-directive finds is written qualified by the directive's namespace where the
// namespace declares it through a function-like macro its own text defines and uses there, as it does where the
// declaration is written out. Eigen's Matrix.h declares Matrix2d, Vector3f and the rest so (EIGEN_MAKE_TYPEDEFS, a name
// pasted with `##`, through EIGEN_MAKE_TYPEDEFS_ALL_SIZES), and Blender's intern/slim names them after `using namespace
// Eigen;` in namespace slim. The converter's list of a namespace's names was the parse's, which reads a macro's use as no
// declaration, so they stayed bare: "'Matrix2d' is not declared", 33 times in slim. A use in a branch the build drops
// declares nothing (Matrix2f, the global one here).
#include "matrix.h"

struct Matrix2f {
  int size() const { return 7; }
};

namespace slim {
using namespace linalg;

int sizes()
{
  Matrix2d a;
  Matrix3d b;
  Matrix3i c;
  Matrix4f d;
  Matrix2f e;
  return a.size() + b.size() + c.size() + d.size() + e.size() + twice(1);
}
}  // namespace slim

int main()
{
  return slim::sizes() == 4 + 9 + 9 + 16 + 7 + 2 ? 0 : 1;
}
