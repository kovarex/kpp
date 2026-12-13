// cppinput: a header whose #if lines read a macro that every #include of it has, its includers defining it first
// (Eigen's StlFunctors.h, which reads EIGEN_COMP_CXXVER, defined in Macros.h, which Eigen/Core includes before it), is
// preprocessed with it, as C++ preprocesses it in every file. Until 2026-12-13 the converter preprocessed it without
// it, kept `pick(int)`, which C++ compiles in no file (each #include, preprocessing the header otherwise, dropping a
// top-level declaration, which kpp has for every file), and `pick(1)` called it: 1, where C++ calls `pick(long)`, 2,
// silently. version() was the #else's 14 there, and an error at the #include.
#include "core.h"

int main()
{
  return pick(1) == 2 && version() == 20 ? 0 : 1;
}
