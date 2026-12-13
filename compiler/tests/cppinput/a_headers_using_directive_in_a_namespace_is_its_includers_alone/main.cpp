// cppinput: a header's using-directive in a namespace (Blender's draw_debug_shared.hh, `namespace blender { using
// namespace blender::math; }`) is every file's in kpp's one program, where C++ has it only in the translation units
// that read the header. A name it finds in a file that none of its translation units reads it in (eval.cpp) is written
// as C++'s translation unit finds it: one the namespace declares there, qualified by it (`lib::both`: a qualified name
// finds the namespace's own declarations before its directives' names, [namespace.qual] 2), the library's as the
// library's (`std::sqrt`, `std::tan`), and one declared closer (the parameter square, bound's structured binding tan
// and sqrt, first_of's condition's tan and init-capture's sqrt, Shape's enumerators) or a using-declaration's (cube in
// cubed's block, twice in eval.h's namespace lib: the math one, not eval.cpp's global one) as it is written. In the
// header and the files that read it (main.cpp) it is written as it is. Until 2026-12-13 eval.cpp's names stayed bare,
// and kpp found lib::math's templates: `UnaryFunc(sqrt)` named no function of that type, `tan(x)` of an int returned an
// int and `both(1.0f)` took the float template's 1001.0, silently (Blender's expr_pylike_eval.cc and fmodifier.cc: 19
// errors of kpp's check).
#include "debug_shared.h"
#include "eval.h"

int main()
{
  double half = 0.5;
  // tan(1) = 1.5574..., beside 2001.0
  bool tangent = lib::tangent_of(1) > 2002.5 && lib::tangent_of(1) < 2002.6;
  return lib::area(2.0) == 12.0 && lib::function_named(true)(16.0) == 4.0 && tangent && lib::scaled(1.5) == 3.0 &&
             lib::cubed(2.0) == 8.0 && lib::doubled(3.0) == 6.0 && lib::bound() == 12.0 &&
             lib::shape_sum() == 12 && lib::first_of(&half) == 0.5 && lib::first_of(nullptr) == 2.0
           ? 0
           : 1;
}
