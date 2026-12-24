// cppinput: a class that declares constructors and no default one has none in C++ ([class.default.ctor] 1), where kpp
// keeps the implicit one beside them (design.md 29): the conversion writes `T() = delete;` before its first constructor,
// in that constructor's access section, so that the traits, a requires clause and `if constexpr` answer as C++'s do.
// A copy or move constructor or a constructor template declared alone takes the default one away too; one that takes no
// arguments (its parameters defaults, a pack, C's `...`, a template's parameters defaults too), `T() = default;`,
// `using Base::Base;` (a base's constructor that takes none default-constructs it in C++) leave it, and nothing is written
// where kpp has none either: a reference member, or a const scalar one, without an initializer. A class template, its
// partial and explicit specializations, a nested class, a local class, a union and a class a macro's expansion defines
// are written alike; a macro's use among a class's members that names the class may declare its default constructor
// (WITH_DEFAULT), and that class gets nothing. Until 2026-12-21 nothing was written, and Unreal's
// IsImplicitlyConstructibleTests and ValueOrErrorTest asserted what C++ does not.
// Printed: each answer of is_default_constructible, which must be clang's for this file (the case's .cpp built by clang
// prints the same line); then the library's containers, std::pair and std::optional used as C++ code uses them with a
// class that has no default constructor, which the deleted one must not refuse.
#include <cstdio>
#include <map>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

class FromInt
{
public:
  FromInt(int value) : value(value) {}
  int value;
};

struct CopyOnly
{
  CopyOnly(const CopyOnly &) = delete;
};

struct MoveOnly
{
  MoveOnly(MoveOnly &&) {}
};

struct FromAny
{
  template<typename U> FromAny(U value) : value(int(value)) {}
  int value;
};

struct FromUndeduced
{
  template<typename U> FromUndeduced(U value = U()) : value(int(value)) {}
  int value;
};

struct FromPack
{
  template<typename... A> FromPack(A &&...) {}
};

struct FromDefaultedTemplate
{
  template<typename U = int> FromDefaultedTemplate(U value = 0) : value(int(value)) {}
  int value;
};

struct AllDefaults
{
  AllDefaults(int a = 1, int b = 2) : sum(a + b) {}
  int sum;
};

struct Defaulted
{
  Defaulted() = default;
  Defaulted(int value) : value(value) {}
  int value = 0;
};

struct CVariadic
{
  CVariadic(...) {}
};

struct Base
{
  Base(int value = 0) : value(value) {}
  int value;
};

struct Inheriting : Base
{
  using Base::Base;
  Inheriting(const char *) : Base(5) {}
};

struct WithReference
{
  WithReference(int &to) : to(to) {}
  int &to;
};

struct WithConst
{
  WithConst(int value) : value(value) {}
  const int value;
};

struct WithMember
{
  WithMember(int value) : member(value) {}
  FromInt member;
};

class Sections
{
public:
  int get() const { return value; }

private:
  Sections(int value) : value(value) {}
  int value;
  friend Sections makeSections();
};

Sections makeSections() { return Sections(3); }

struct OneLine { public: OneLine(int value) : value(value) {} int value; };

union Bits
{
  Bits(int whole) : whole(whole) {}
  int whole;
  float real;
};

template<typename T>
struct Holder
{
  Holder(T value) : value(value) {}
  T value;
};

template<typename T>
struct Holder<T *>
{
  Holder(T *value, int count) : value(value), count(count) {}
  T *value;
  int count;
};

template<>
struct Holder<bool>
{
  Holder() : value(true) {}
  bool value;
};

struct Outer
{
  struct Inner
  {
    Inner(int value) : value(value) {}
    int value;
  };
};

template<typename T> concept Small = sizeof(T) <= 8;

struct Pointer
{
  int value = 0;
  // (Unreal's UE_REQUIRES written out: the header over several lines and a requires clause, which stay with it)
  template <
    typename U
  > requires (!!(sizeof(U) > 0)) && Small<U
  >
  Pointer(U from) : value(int(from)) {}
};

#define CONSTRAINED(Name) \
  struct Name \
  { \
    template<typename U> requires Small<U> Name(U from) : value(int(from)) {} \
    template<typename U = int> requires Small<U> Name() : value(3) {} \
    int value; \
  };

CONSTRAINED(Picked)

#define WRAPPER(Name, T) \
  struct Name \
  { \
    Name(T value) : value(value) {} \
    T value; \
    struct Part \
    { \
      template<typename U> Part(U) {} \
    }; \
  };

WRAPPER(Meters, int)

#define WRAPPER_WITH_DEFAULT(Name, T) \
  struct Name \
  { \
    explicit Name(T value = T()) : value(value) {} \
    T value; \
  };

WRAPPER_WITH_DEFAULT(Seconds, int)

#define FROM_TEXT(Name) \
  Name(const char *text) : length(int(sizeof(text))) {}

#define WITH_DEFAULT(Name) \
  Name() = default; \
  FROM_TEXT(Name)

struct Labelled
{
  WITH_DEFAULT(Labelled)
  Labelled(int length) : length(length) {}
  int length = 0;
};

template<typename T> constexpr int canDefault() { return std::is_default_constructible_v<T> ? 1 : 0; }

template<typename T> int makeOrNot()
{
  if constexpr (std::is_default_constructible_v<T>)
    return 1;
  else
    return 2;
}

int localAnswer()
{
  struct Local
  {
    Local(int value) : value(value) {}
    int value;
  };
  Local local(4);
  return canDefault<Local>() * 10 + local.value;
}

int main()
{
  int answers[] = {canDefault<FromInt>(), canDefault<CopyOnly>(), canDefault<MoveOnly>(), canDefault<FromAny>(),
                   canDefault<FromUndeduced>(), canDefault<FromPack>(), canDefault<FromDefaultedTemplate>(),
                   canDefault<AllDefaults>(), canDefault<Defaulted>(), canDefault<CVariadic>(), canDefault<Inheriting>(),
                   canDefault<WithReference>(), canDefault<WithConst>(), canDefault<WithMember>(), canDefault<Sections>(),
                   canDefault<OneLine>(), canDefault<Bits>(), canDefault<Holder<int>>(), canDefault<Holder<int *>>(),
                   canDefault<Holder<bool>>(), canDefault<Outer::Inner>(), makeOrNot<FromInt>(), makeOrNot<Defaulted>(),
                   localAnswer(), canDefault<Meters>(), canDefault<Meters::Part>(), canDefault<Seconds>(),
                   canDefault<Labelled>(), canDefault<Pointer>(), canDefault<Picked>()};
  const int expected[] = {0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 2, 1, 4, 0, 0, 1, 1, 0, 1};
  int wrong = 0;
  for (int i = 0; i < int(sizeof(answers) / sizeof(answers[0])); ++i)
  {
    printf("%d ", answers[i]);
    if (answers[i] != expected[i])
      wrong = i + 1;
  }
  printf("\n");
  if (wrong)
    return wrong;

  // (the constructors that do run)
  AllDefaults all;
  Inheriting inheriting;
  Inheriting named("x");
  FromPack pack;
  FromDefaultedTemplate templated;
  Pointer pointer(7);
  Picked picked;
  if (pointer.value != 7 || picked.value != 3)
    return 32;
  if (all.sum != 3 || inheriting.value != 0 || named.value != 5 || templated.value != 0 || makeSections().get() != 3)
    return 30;
  (void)pack;

  // (the library's types with a class that has no default constructor, as C++ code uses them)
  std::vector<FromInt> values;
  values.push_back(FromInt(1));
  values.emplace_back(2);
  values.reserve(8);
  values.insert(values.begin(), FromInt(0));
  values.resize(5, FromInt(9));
  values.erase(values.begin());
  std::vector<FromInt> copied = values;
  std::vector<FromInt> filled(2, FromInt(7));
  std::unordered_map<int, FromInt> byKey;
  byKey.emplace(1, FromInt(10));
  byKey.insert(std::make_pair(2, FromInt(20)));
  std::map<int, FromInt> ordered;
  ordered.emplace(3, FromInt(30));
  std::pair<FromInt, int> pair(FromInt(4), 5);
  std::optional<FromInt> maybe;
  maybe.emplace(6);
  int total = 0;
  for (const FromInt &v : copied)
    total += v.value;
  total += filled[1].value + byKey.at(1).value + byKey.find(2)->second.value + ordered.at(3).value + pair.first.value +
           maybe->value;
  printf("%d\n", total);
  return total == 1 + 2 + 9 + 9 + 7 + 10 + 20 + 30 + 4 + 6 ? 0 : 31;
}
