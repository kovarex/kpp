// A template of a header finds a source file's `static` function by an argument of a class that the function takes, where the
// file has it instantiated ([basic.lookup.argdep], [temp.dep.candidate]). kpp's instance is the program's, which sees no file's
// private names: with the function written private the call was an error, or took the header's function for a number by a
// conversion, silently. It is written global, its `static` gone, where nothing else of the program is like it.
#include "keys.h"
#include "shared.h"
#include <cstdio>
// What the headers' templates call.
static unsigned typeHash(const Shared& s) { return unsigned(s.id) * 10; }
static unsigned typeHash(Kind k) { return unsigned(k) * 100; }
static unsigned typeHash(const Box<Shared>& b) { return unsigned(b.held.id) * 11; }
namespace
{
  // Of a class of the file's own, whose instances see the file's names.
  struct Own { int id; operator unsigned long long() const { return 3; } };
  unsigned typeHash(const Own& o) { return unsigned(o.id) * 12; }
}
static unsigned typeHash(const Alias* const& p, int more = 1) { return unsigned(p->id) * 13 + more; }
namespace lib
{
  static unsigned rate(const Item& i) { return unsigned(i.id) * 14; }
  static unsigned rate(const Item::Part& p) { return unsigned(p.n) * 15; }
  // (an unnamed namespace's is found by an argument of its own classes alone: the header's template calls the one for a number)
  namespace
  {
    unsigned rate(const deep::Far& f) { return unsigned(f.id) * 16; }
    unsigned rate(const Item* p) { return unsigned(p->id) * 17; }
  }
  unsigned near() { return rate(deep::Far{1}); }
}
// Not one that the header's templates call: the file's own.
static unsigned other(const Shared& s) { return unsigned(s.id) + 1; }
// Two files have one of these parameters: each its own.
static unsigned weigh(const Shared& s) { return unsigned(s.id) + 2; }
int second();
int main()
{
  Shared shared{3};
  unsigned a = Keys<Shared>{shared}.hash(), b = Keys<Kind>{Kind::Large}.hash(), c = Keys<Box<Shared>>{{shared}}.hash(), d = Keys<Own>{{4}}.hash();
  unsigned e = Keys<const Alias*>{&shared}.hash(), f = Keys<int>::both(&shared, 6);
  unsigned g = lib::rated(lib::Item{2}), h = lib::rated(lib::Item::Part{3});
  unsigned i = lib::rated(lib::deep::Far{1}), j = lib::near();
  std::printf("%u %u %u %u %u %u %u %u %u %u %u %u %d\n", a, b, c, d, e, f, g, h, i, j, other(shared), weigh(shared), second());
  return a == 30 && b == 500 && c == 33 && d == 48 && e == 40 && f == 45 && g == 28 && h == 45 && i == 3005 && j == 16 && other(shared) == 4 && weigh(shared) == 5 &&
             second() == 9
           ? 0
           : 1;
}
