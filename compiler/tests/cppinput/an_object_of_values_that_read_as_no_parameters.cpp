// Objects whose parentheses hold a value that is no parameter, beside the most vexing parse's (a conversion error,
// a_function_declaration_read_as_an_object_is_an_error): an operator, a call, a member, a literal, a
// second argument that is a variable, parentheses or braces around the value, a macro's name (Bullet's BT_LARGE_FLOAT),
// a template parameter's member (ceres' `ParameterDims::kNumParameters`).
#include <utility>
#ifdef WIDE
#define LARGE 40
#else
#define LARGE 20
#endif
int made = 0;
struct Lock { int value; explicit Lock(int v) : value(v) {} };
struct Guard
{
  int value;
  explicit Guard(Lock lock) : value(lock.value) { ++made; }
  Guard(Lock lock, int more) : value(lock.value + more) { ++made; }
};
int twice(int a) { return a * 2; }
Lock lockOf(int a) { return Lock(a); }
struct Dims { static constexpr int count = 3; };
template <typename T> int ofDims() { Lock lock(T::count); return lock.value; }

int main()
{
  int x = 5;
  Lock lock(x);
  Guard sum(Lock(x + 1));
  Guard call(Lock(twice(x)));
  Guard made1(lockOf(x));
  Guard member(Lock(lock.value));
  Guard literal(Lock(5));
  Guard second(Lock(x), x);
  Guard parentheses((Lock(x)));
  Guard braces(Lock{x});
  Guard moved(std::move(lock));
  Guard macro(Lock(LARGE));
  int total = sum.value + call.value + made1.value + member.value + literal.value + second.value +
              parentheses.value + braces.value + moved.value + macro.value + ofDims<Dims>();
  return made == 10 && total == 6 + 10 + 5 + 5 + 5 + 10 + 5 + 5 + 5 + 20 + 3 ? 0 : 1;
}
