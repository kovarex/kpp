// cppinput: a bare name in a class outside the contexts in which the class is complete (an alias, a declared type, a static
// member's initializer, a static assertion, an enumerator, a default template argument, explicit(...)) finds only the members
// declared before it ([class.mem.general] 7), else the name around the class: Unreal's TIsReinterpretableRangeType, whose
// alias `decltype(GetData(...))` names the global GetData, a static GetData following further down
#include <type_traits>
int pick(long) { return 1; }
char pick(int) { return 2; }
double pick(char) { return 3; }
const int limit = 7;
enum class Kind : char { A, B };
template<typename T> T make();
template<typename T> int taken(const T&) { return 10; }

struct Before
{
  using Type = decltype(pick(1));                       // the global pick: char
  static constexpr int bytes = sizeof(pick('a'));       // double
  static_assert(sizeof(pick(1)) == 1, "the global pick");
  static_assert(sizeof(Kind) == 1, "the global Kind");
  enum { Count = limit };                               // 7
  int numbers[limit];                                   // 7
  Kind kind = Kind::A;                                  // the global one
  template<typename T = decltype(pick(1))> static int size() { return int(sizeof(T)); }
  static auto returned(int x) -> decltype(pick(x));     // char
  static int within(int x) { return pick(x); }          // the member: a function's body
  int kept = pick(1);                                   // the member: a default member initializer
  static int byDefault(int x = pick(1)) { return x; }   // the member: a default argument
  static int quiet() noexcept(sizeof(pick(1)) == 4) { return 1; } // the member: a noexcept-specifier
  static int pick(int) { return 50; }
  static const int limit = 3;
  using After = decltype(pick(1));                      // the member: int
  int more[limit];                                      // 3
  static auto returnedAfter(int x) -> decltype(pick(x)) { return pick(x); }
};
auto Before::returned(int x) -> decltype(::pick(x)) { return ::pick(x); }

template<typename T> struct Generic
{
  using Type = decltype(taken(make<T>()));              // the global taken: int
  static constexpr int bytes = sizeof(taken(make<T>()));
  static auto returned(const T& x) -> decltype(taken(x)) { return taken(x) == 0.5 ? 1 : 0; }
  explicit(sizeof(taken(make<T>())) == 8) Generic(int) {}
  template<typename U> static double taken(const U&) { return 0.5; }
  using After = decltype(taken(make<T>()));             // the member: double
  static int within(const T& x) { return taken(x) == 0.5 ? 1 : 2; }
};

struct Outer
{
  static short own(int) { return 4; }
  struct Inner
  {
    using Type = decltype(pick(1));                     // the global pick: char
    using Around = decltype(own(1));                    // Outer's: short
    static int within() { return pick(1); }             // Outer's: 60
    static double own(int) { return 5; }
  };
  static int pick(int) { return 60; }
  struct Later
  {
    using Type = decltype(pick(1));                     // Outer's: int
  };
};

struct Base
{
  static short pick(int) { return 6; }
  static const int limit = 5;
};
struct Derived : Base
{
  using Type = decltype(pick(1));                       // the base's, a complete class: short
  int numbers[limit];                                   // 5
  static int within() { return int(sizeof(pick(1))); }  // the member: double
  static double pick(int) { return 7; }
  static const int limit = 2;
  using After = decltype(pick(1));                      // the member: double
  int more[limit];                                      // 2
};

struct Union
{
  static constexpr int before = sizeof(pick(1)) + limit; // the global ones: 1 + 7
  union
  {
    int pick;
    char first;
  };
  enum { limit = 2 };
  static constexpr int after = limit;                   // 2
};

// A class's own name before its constructor, a class and its member of one name, a base's before the using-declaration that
// brings the base's constructors: the class.
struct Own
{
  using Itself = Own;
  Own* next = nullptr;
  static constexpr int bytes = sizeof(Own*);
  Own(int x) : value(x) {}
  int value;
};
struct node
{
  struct node* next;
  int node;
};
struct Heir : Own
{
  Own* parent = nullptr;
  static int twice(const Own& own) { return own.value * 2; }
  using Own::Own;
};

int main()
{
  Before b{};
  if (sizeof(Before::Type) != 1 || Before::bytes != 8 || Before::Count != 7 || sizeof(b.numbers) != 7 * sizeof(int) || sizeof(b.kind) != 1)
    return 1;
  if (Before::size() != 1 || sizeof(Before::returned(1)) != 1 || Before::returned(1) != 2)
    return 2;
  if (Before::within(1) != 50 || b.kept != 50 || Before::byDefault() != 50)
    return 3;
  if (sizeof(Before::After) != 4 || sizeof(b.more) != 3 * sizeof(int) || Before::returnedAfter(1) != 50)
    return 4;
  if (sizeof(Generic<int>::Type) != 4 || Generic<int>::bytes != 4 || sizeof(Generic<int>::returned(1)) != 4 || Generic<int>::returned(1) != 1)
    return 5;
  if (!std::is_convertible_v<int, Generic<int>> || sizeof(Generic<int>::After) != 8 || Generic<int>::within(1) != 1)
    return 6;
  if (sizeof(Outer::Inner::Type) != 1 || sizeof(Outer::Inner::Around) != 2 || Outer::Inner::within() != 60 || sizeof(Outer::Later::Type) != 4)
    return 7;
  Derived d{};
  if (sizeof(Derived::Type) != 2 || sizeof(d.numbers) != 5 * sizeof(int) || Derived::within() != 8 || sizeof(Derived::After) != 8 || sizeof(d.more) != 2 * sizeof(int))
    return 8;
  if (Union::before != 8 || Union::after != 2)
    return 9;
  Own::Itself own(3);
  Heir heir(4);
  heir.parent = &own;
  struct node first{nullptr, 5};
  struct node second{&first, 6};
  if (heir.parent->value != 3 || Heir::twice(heir) != 8 || heir.next || Own::bytes != sizeof(void*) || second.next->node != 5 || second.node != 6)
    return 10;
  return 0;
}
