// cppinput: a template's head that a macro writes is its declaration's, as one that is written out: `implicit` of a
// constructor or a conversion function stands after it, and after a macro of an attribute, `explicit` behind it goes
// (until 2026-12-29 the first was left out, or written before `[[nodiscard]]`, and the second stayed), `private` stands
// before it (until then it was lost, or a `static` stayed), and a forward declaration goes with it.
#include <type_traits>
#define CONSTRAINED(condition, ...) \
  template <__VA_ARGS__, typename std::enable_if<(condition), int>::type = 0> requires(condition)
#define TEMPLATED(...) template <__VA_ARGS__>
#define TEMPLATE_T template <typename T>
#define ALWAYS_INLINE __attribute__((always_inline))
#define ATTRIBUTE(x) __attribute__((x))
#define NODISCARD [[nodiscard]]
#define NOTHING

template <bool IsConst>
struct Iterator
{
  const int* at = nullptr;
  int made = 0;

  NODISCARD
  Iterator() noexcept = default;
  NODISCARD
  explicit Iterator(int* p) noexcept : at(p), made(1) {}
  CONSTRAINED(C, bool C = IsConst)
  NODISCARD
  explicit Iterator(const int* p) noexcept : at(p), made(2) {}
  CONSTRAINED(C, bool C = IsConst)
  NODISCARD
  Iterator(const Iterator<false>& other) noexcept : at(other.at), made(3) {}
  TEMPLATED(typename T, typename std::enable_if<sizeof(T) == 1, int>::type = 0)
  NOTHING Iterator(T value) noexcept : made(int(value)) {}
  TEMPLATE_T requires(sizeof(T) == 2)
  explicit Iterator(T value) noexcept : made(int(value) * 2) {}
  CONSTRAINED(C, bool C = IsConst)
  operator const int*() const { return at; }
  TEMPLATED(bool C = IsConst, typename std::enable_if<!C, int>::type = 0) ALWAYS_INLINE operator int() const { return made; }
  TEMPLATED(bool C = IsConst, typename std::enable_if<!C, int>::type = 0) explicit operator bool() const { return at != nullptr; }
};

struct Number
{
  int value = 0, kind = 0;

  TEMPLATED(typename T, typename std::enable_if<std::is_same<T, int>::value, int>::type = 0)
  Number(T v);
  TEMPLATE_T explicit Number(const T* v, int k);
  NODISCARD Number(double v) : value(int(v * 10)), kind(3) {}
  ALWAYS_INLINE explicit Number(char c) : value(c), kind(4) {}
  NODISCARD operator double() const { return value / 10.0; }
};
template <typename T, typename std::enable_if<std::is_same<T, int>::value, int>::type>
Number::Number(T v) : value(v), kind(1) {}
TEMPLATE_T
Number::Number(const T* v, int k) : value(int(*v)), kind(k) {}

struct Held
{
  int value;

  ALWAYS_INLINE Held(int v) : value(v) {}
  ATTRIBUTE(noinline) Held(const char* text) : value(text[0]) {}
  ATTRIBUTE(noinline) explicit Held(double v) : value(int(v) * 2) {}
  ALWAYS_INLINE operator int() const { return value; }
};

TEMPLATED(typename T)
struct Later;
CONSTRAINED(sizeof(T) > 1, typename T)
[[nodiscard]] static T twice(T v) { return v + v; }
TEMPLATED(typename T) static T quadruple(T v) { return v * 4; }
TEMPLATED(typename T)
static T ten = T(10);
TEMPLATE_T
inline T thrice(T v);
int six() { return thrice(2); }
TEMPLATE_T
inline T thrice(T v) { return v * 3; }
TEMPLATED(typename T)
struct Later
{
  T v;
};

static int madeOf(Iterator<true> it) { return it.made; }
static int kindOf(const Number& n) { return n.kind * 100 + n.value; }
ATTRIBUTE(noinline) static int doubled(Held h) { return h + h; }

int main()
{
  int v = 5;
  const int c = 6;
  Iterator<false> f(&v);
  Iterator<true> a = f, b(&c);
  a = f;
  bool right = a.made == 3 && b.made == 2 && madeOf(f) == 3 && madeOf('a') == 97 && Iterator<false>(short(9)).made == 18;
  const int* at = a;
  int made = f;
  right = right && at == &v && made == 1 && bool(f) && !std::is_convertible<const int*, Iterator<true>>::value;
  right = right && kindOf(23) == 123 && kindOf(2.5) == 325 && kindOf(Number(&v, 7)) == 705 && Number('a').kind == 4;
  double tenth = Number(15);
  right = right && twice(4) == 8 && quadruple(2) == 8 && ten<int> == 10 && six() == 6 && Later<int>{7}.v == 7;
  right = right && doubled(4) == 8 && doubled("a") == 194 && Held(2.5) == 4;
  return right && tenth == 1.5 ? 0 : 1;
}
