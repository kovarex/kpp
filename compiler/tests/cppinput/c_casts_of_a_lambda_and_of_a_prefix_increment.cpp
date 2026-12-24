// cppinput: a C cast of a lambda to a type named without template arguments, `(Allocator)[](const Parameters&) { ... }`
// (Unreal's PCGGraphExecutor.h), and one of a prefix increment, `(unsigned)++count` (SparseVolumeTextureData.cpp), are casts;
// an element of a parenthesized array, called or with its result's member taken, stays one
#include <functional>
struct Parameters { int count; };
struct Context { int made; };
typedef Context* (*Allocator)(const Parameters&);
using Step = std::function<int(int)>;
struct Elements
{
  Allocator allocator = (Allocator)[](const Parameters& parameters) { return new Context{parameters.count + 1}; };
  Allocator other = (Allocator)[](const Parameters& parameters) -> Context* { return new Context{parameters.count + 2}; };
};
int twice(int x) { return 2 * x; }
int thrice(int x) { return 3 * x; }
Context kept{5};
Context* keep(int more) { kept.made += more; return &kept; }
int main()
{
  Elements elements;
  Context* made = elements.allocator(Parameters{3});
  Context* more = elements.other(Parameters{3});
  int factor = 4;
  Step scaled = (Step)[factor](int x) { return x * factor; };
  Step shifted = (Step)[&](int x) -> int { return x + factor; };
  Step none = (Step)[=](int) mutable { return factor; };
  int (*steps[])(int) = {twice, thrice};
  Context* (*keepers[])(int) = {keep};
  int i = 0;
  int stepped = (steps)[i](4);
  int member = (keepers)[i](2)->made;
  unsigned pages = 0;
  long index = (long)++pages;
  using Page = unsigned;
  Page next = (Page)++pages;
  int down = (int)--i;
  int total = made->made * 1000 + more->made * 100 + scaled(2) + shifted(3) + none(0) + stepped + member;
  delete made;
  delete more;
  return total == 4000 + 500 + 8 + 7 + 4 + 8 + 7 && index == 1 && next == 2 && down == -1 ? 0 : 1;
}
