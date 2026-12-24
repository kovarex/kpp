// cppinput: a bare name that a namespace declares only further down in the file is, before that, what the scopes around the
// namespace have ([basic.lookup.unqual] 1): it is written with the namespace C++ finds it in, as kpp's declarations have no
// order. Blender's node_shader_tex_checker.cc, whose functions use DNA's struct NodeTexChecker and whose namespace declares a
// class NodeTexChecker of its own below them: "NodeTexChecker has no member 'base'"; a type or a function that fits both was
// the other one, silently.
struct Checker
{
  int base = 7;
};
int scale(long x) { return int(x); }

namespace blender
{
struct Wave
{
  int size = 3;
};
template<typename T> struct Row
{
  T cells[2];
};
int pick(long) { return 1; }
const int limit = 5;

namespace nodes
{
static int init()
{
  Checker *tex = new Checker();                    // the global struct
  const int base = tex->base + int(sizeof(Checker));
  delete tex;
  return base;                                     // 11
}
static int wave(const Wave &w) { return w.size; }  // blender::Wave: 3
static int picked() { return pick(1) + scale(2); } // blender::pick and the global scale: 3
static int numbers[limit];                         // 5
template<typename T> static int inTemplate(T)
{
  Wave w;
  return w.size + pick(1);                         // 4
}
using Row = Row<char>;                             // an alias is not in scope in its own type

class Checker : public Wave                        // blender::Wave
{
public:
  int base() const { return 50 + size; }
};
struct Wave
{
  int size = 100;
  double more = 0;
};
int pick(int) { return 2; }
int scale(int x) { return x * 10; }
const int limit = 9;

static int after()
{
  Checker c;
  Wave w;
  return c.base() + w.size + pick(1) + scale(2) + limit + int(sizeof(Row)); // 53 + 100 + 2 + 20 + 9 + 2
}
int all()
{
  return init() == 11 && wave(blender::Wave()) == 3 && picked() == 3 && sizeof(numbers) == 5 * sizeof(int) && inTemplate(1) == 4 &&
         after() == 186;
}
} // namespace nodes
} // namespace blender

int main() { return blender::nodes::all() ? 0 : 1; }
