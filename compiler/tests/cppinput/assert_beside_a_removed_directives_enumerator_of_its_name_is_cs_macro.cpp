// cppinput: `assert(x)` is C's macro, which the preprocessor takes before any lookup, also where a removed
// using-directive's namespace declares the name, as an enumerator of Blender's shader tool does (`using namespace
// metadata;` with metadata::Builtin::assert). Until 2026-12-22 it was written `metadata::assert(x)`, a call of the number.
#include <cassert>
#include <cstdio>

namespace metadata
{
constexpr int hash(const char* name) { return name[0]; }
enum Builtin { printed = hash("printf"), assert = hash("assert"), stored = 3 };
struct Source
{
  int size = 0;
};
}

namespace tool
{
using namespace metadata;

struct Parser
{
  Source source;
  explicit Parser(int size)
  {
    source.size = size;
    assert(source.size > 0);
  }
  int kind() const
  {
    assert(source.size != stored && "a text");
    return source.size > 4 ? Builtin::assert : printed;
  }
};
}

int main()
{
  const tool::Parser small(4), large(8);
  assert(small.kind() != large.kind());
  printf("%d %d\n", small.kind(), large.kind());
  return 0;
}
