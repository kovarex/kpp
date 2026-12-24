// A source file's `using namespace lexit;` in its namespace block goes, and the names it finds are written qualified,
// `lexit::Else`; but not an enumerator's own name in its declaration, nor a name that C++ finds as a closer enumerator
// first ([basic.lookup.unqual]): a scoped enumeration's own in its braces after its definition, a function body's
// enumeration's in its block, and those of a `using enum Palette;` in a block, a namespace and a class. Each was written
// `lexit::`: the declarations a parse error (Blender's gpu_shader_preprocessor.cc, `enum class DirectiveType : char {
// Define = TokenType::Define, ...}`), and a use the other namespace's value without an error (DirectiveType::If 6, not 7;
// a block's Undef 2, not 60; Local::Else 6, not 71; a using enum's Define 1, not 2, Endif 5, not 80). An enumerator's
// own initializer names the directive's (`Undef = Undef + 10` is 12: [basic.scope.pdecl] 3).
#include <cstdio>

namespace lexit {
enum TokenType : unsigned char { Define = 1, Undef = 2, If = 3, Else = 4, Endif = 5 };
}

namespace gpu {
using namespace lexit;

enum class DirectiveType : char {
  Define = TokenType::Undef,
  Undef = TokenType::Define,
  If = Define + 5,
};

enum class Palette { Endif = 80 };

static int local_enum()
{
  enum { Undef = 60 };
  return Undef;
}

static int own_initializer()
{
  enum { Undef = Undef + 10 };
  return Undef;
}

static int local_scoped_enum()
{
  enum class Local { Endif = 70, Else = Endif + 1 };
  return int(Local::Else);
}

static int block_using_enum()
{
  using enum DirectiveType;
  return int(Define);
}

namespace paint {
using enum Palette;

static int endif_color() { return int(Endif); }
}

struct Painter {
  using enum Palette;

  int color() const { return int(Endif); }
};

static int directive_else() { return Else; }

static int directive_if() { return If + 0; }

int sum()
{
  return int(DirectiveType::If) + local_enum() + own_initializer() + local_scoped_enum() + block_using_enum() +
         paint::endif_color() + Painter().color() + directive_else() + directive_if();
}

void print()
{
  printf("%d %d %d %d %d %d %d %d %d\n", int(DirectiveType::If), local_enum(), own_initializer(), local_scoped_enum(),
         block_using_enum(), paint::endif_color(), Painter().color(), directive_else(), directive_if());
}
}  // namespace gpu

int main()
{
  gpu::print();
  return gpu::sum() == 7 + 60 + 12 + 71 + 2 + 80 + 80 + 4 + 3 ? 0 : 1;
}
