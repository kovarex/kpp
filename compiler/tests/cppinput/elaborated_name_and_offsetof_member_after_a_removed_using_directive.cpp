// cppinput: after a source file's using-directive, which goes (kpp has no translation units), a class's name after its
// class-key in a use (`struct Brush *`, `sizeof(struct Brush)`, `offsetof(struct Brush, size)`) is written qualified by
// the directive's namespace, as any other name the directive finds, and offsetof's member designator is a member's name,
// which is never qualified. Until 2026-12-07 `struct Brush` stayed as written, in kpp a new global struct only declared
// (as in C++ where no Brush is found), and the designator was written `blender::size`: Blender's makesdna writes
// dna_verify.cc, `using namespace blender;` and 10,917 static_asserts of `offsetof(struct Brush, id)` and `sizeof(struct
// Brush)`, 18,879 errors of kpp's check of Blender's conversion.
#include <cstddef>

namespace blender
{
struct Brush
{
  int id = 3;
  int size = 4;
};

int size()
{
  return 8;
}
}

using namespace blender;

static_assert(offsetof(struct Brush, size) == 4, "DNA member offset verify");
static_assert(sizeof(struct Brush) == 8, "DNA struct size verify");

static int read_id(const struct Brush *brush)
{
  return brush->id;
}

int main()
{
  struct Brush brush;
  return read_id(&brush) == 3 && size() == 8 ? 0 : 1;
}
