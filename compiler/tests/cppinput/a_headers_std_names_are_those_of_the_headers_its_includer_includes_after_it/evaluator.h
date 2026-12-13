// Eigen's Core/CoreEvaluators.h: it includes nothing that declares internal's names, which the module header includes
// before it.
#pragma once

namespace lib
{
namespace internal
{
template <typename T>
struct is_small : bool_constant<(sizeof(T) <= 2)>
{
};

struct linear_access : true_type
{
};
}

template <typename T>
struct evaluator
{
  int coeff(internal::true_type /* linear */) const { return 1; }
  int coeff(internal::false_type /* not linear */) const { return 2; }
  int run() const { return coeff(internal::bool_constant<internal::is_small<T>::value>()); }
};
}
