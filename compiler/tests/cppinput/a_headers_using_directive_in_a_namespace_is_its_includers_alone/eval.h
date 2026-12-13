#pragma once
#include "lib_math.h"

namespace lib {
using UnaryFunc = double (*)(double);
using lib::math::twice;

double both(double a);
UnaryFunc function_named(bool root);
double tangent_of(int x);
double scaled(double square);
double cubed(double x);
double doubled(double x);
double bound();
double first_of(const double *values);
int shape_sum();
}  // namespace lib
