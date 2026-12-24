// cppinput: a name before `::` finds namespaces and types alone ([basic.lookup.qual] 1), so that one which a removed
// using-directive finds is written qualified beside a data member, a parameter, a local variable, an enumerator or a
// function of the same name: `metadata::Source &metadata;`, of a class in Blender's shader tool. A type of the name in
// the class around it hides it. Until 2026-12-22 each of these left the name as written, a type that kpp did not know.
#include <cstdio>

namespace lib
{
namespace metadata
{
struct Source
{
  int size = 3;
};
inline int doubled(int value) { return value * 2; }
}
namespace color
{
struct Rgb
{
  int red = 7;
};
}
}

namespace tool
{
using namespace lib;

enum Kind { color = 40, plain };

struct Context
{
  metadata::Source &metadata;
  int calls = 0;

  explicit Context(metadata::Source &metadata) : metadata(metadata) {}
  int size(const color::Rgb &rgb) const { return metadata::doubled(metadata.size) + rgb.red + color + calls; }
};

struct Own
{
  struct metadata
  {
    struct Source
    {
      int size = 100;
    };
  };
  metadata::Source source;
};

int local()
{
  metadata::Source metadata;
  metadata.size = 5;
  metadata::Source other;
  return metadata.size * 10 + other.size;
}
}

int main()
{
  lib::metadata::Source source;
  tool::Context context(source);
  source.size = 8;
  const int size = context.size(lib::color::Rgb()), own = tool::Own().source.size;
  printf("%d %d %d\n", size, tool::local(), own);
  return 0;
}
