// cppinput: an unqualified name in a class that a function template declares, whose base is another class of the same
// template: C++ looks it up in no base that depends on the template's parameters, so it is the enumerator, the type or the
// function around the class; the same classes in a plain function find the base's own.
#include <cstdio>
enum { n = 9 };
using X = long long;
static int made() { return 7; }
template<typename T>
int inTemplate()
{
  struct Base { enum { n = 3 }; using X = signed char; static int made() { return 1; } int cell = 5; };
  struct Own : Base { static constexpr int at() { return int(n) * 10 + int(sizeof(X)); } static int call() { return made(); } int own() { return this->cell + Base::made(); } };
  return Own::at() * 100 + Own::call() * 10 + Own().own();
}
int inPlain()
{
  struct Base { enum { n = 3 }; using X = signed char; static int made() { return 1; } int cell = 5; };
  struct Own : Base { static constexpr int at() { return int(n) * 10 + int(sizeof(X)); } static int call() { return made(); } int own() { return cell + Base::made(); } };
  return Own::at() * 100 + Own::call() * 10 + Own().own();
}
int main()
{
  printf("%d %d\n", inTemplate<int>(), inPlain());
  return inTemplate<int>() == 9876 && inPlain() == 3116 ? 0 : 1;
}
