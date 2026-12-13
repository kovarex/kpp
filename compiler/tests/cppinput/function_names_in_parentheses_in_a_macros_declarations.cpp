// A function's name in parentheses in a macro's declarations, Eigen's (GlobalFunctions.h's `inline const
// Eigen::CwiseUnaryOp<...>(NAME)(const Eigen::ArrayBase<Derived>& x)`, EIGEN_MAKE_CWISE_BINARY_OP's `(METHOD)(`
// with METHOD `operator-`), written so that a function-like macro of the name does not expand there, which kpp's
// grammar reads as a call: the name alone, where the expansion declares, at namespace and class scope. A name in
// parentheses called in the expansion's function bodies and initializers stays as it is.
template <typename T>
struct Box
{
  T value;
  Box(T v) : value(v) {}
  int operator()(int x) const { return int(value) + x; }
};

#define DECLARE_WRAP(NAME, DOC_OP, DOC_DETAILS) \
  template <typename T>                         \
  inline const Box<T>(NAME)(const T& x)         \
  {                                             \
    return Box<T>(x);                           \
  }

#define DECLARE_TWICE(NAME, FUNCTION)                   \
  inline int(NAME)(int x)                               \
  {                                                     \
    return (FUNCTION)(x) * 2;                           \
  }                                                     \
  const int NAME##_of_three = Box<int>(three)(2);        \
  inline Box<int>& (NAME##_box)(Box<int>& b)            \
  {                                                     \
    b.value *= 2;                                       \
    return b;                                           \
  }

#define DECLARE_SUBTRACT(METHOD)            \
  Number& (METHOD)(const Number& other)     \
  {                                         \
    value -= other.value;                   \
    return *this;                           \
  }

int increment(int x) { return x + 1; }
const int three = 3;

namespace numbers
{
DECLARE_WRAP(wrap, wraps a value,\sa Box)
DECLARE_TWICE(twice, increment)
}

struct Number
{
  int value = 0;
  DECLARE_SUBTRACT(operator-=)
};

int main()
{
  Number a, b;
  a.value = 10;
  b.value = 3;
  a -= b;
  Box<int> four(4);
  int boxed = numbers::wrap(4).value + numbers::twice_box(four).value;
  return a.value == 7 && numbers::twice(1) == 4 && numbers::twice_of_three == 5 && boxed == 12 ? 0 : 1;
}
