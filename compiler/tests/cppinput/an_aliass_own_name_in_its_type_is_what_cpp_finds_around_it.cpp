// cppinput: an alias's own name in its type, `using Handle = Handle;`, is what C++ finds around the alias
// The alias is declared after its type ([basic.scope.pdecl] 3), so its own name there is a base class's, a using-directive's
// or one further out, as kpp finds it too: it stays as it is written, or gets the namespace of a using-directive that the
// conversion takes out. Unreal has such an alias in a class (NetStatsUtils.h) and in a class nested in the one that declares
// the name (SceneCulling.h). Until 2026-12-22 written `::Handle`, another class, silently, where a global one of the name is
// beside it.

struct Handle { int size() const { return 1; } };
struct Block { int size() const { return 2; } };
struct Node
{
  struct Child { int size() const { return 3; } };
};
struct Path { int size() const { return 4; } };
enum class Mode { Global = 5 };

namespace geo
{
  struct Handle { int size() const { return 10; } };
  enum class Mode { Inner = 30 };
  template <typename T> struct Cell
  {
    T value;
    int size() const { return 40; }
  };
  struct Node
  {
    struct Child { int size() const { return 50; } };
  };

  class Constraints
  {
  public:
    using Handle = Handle;
    using Mode = Mode;
    using Block = Block; // the global one: geo has none
    using Cell = Cell<int>;
    using Node = Node::Child;
    int total() const { return Handle().size() + int(Mode::Inner) + Block().size() + Cell().size() + Node().size(); }
  };

  namespace detail
  {
    using Handle = Handle;
    typedef Node::Child Node;
    inline int total() { return Handle().size() + Node().size(); }
  }

  inline int local()
  {
    using Handle = Handle;
    typedef Node::Child Node;
    return Handle().size() + Node().size();
  }
}

// a class around it has one
struct Culling
{
  struct Block { int size() const { return 20; } };
  struct Volume
  {
    using Block = Block;
    using Handle = Handle*;
    int total() const { return Block().size() + int(sizeof(Handle) == sizeof(void*)); }
  };
};

// a base class has one, before one that a using-directive finds
namespace shapes
{
  struct Handle { int size() const { return 1000; } };
  struct Label { int size() const { return 2000; } };
  struct Block { int size() const { return 3000; } };
}
struct Base
{
  struct Label { int size() const { return 100; } };
};
using namespace shapes;
struct Derived : Base
{
  using Label = Label;
  int total() const { return Label().size(); }
};
// one that only the using-directive finds
struct Drawing
{
  using Label = Label;
  Label title;
  int total() const { return title.size(); }
};
inline int titled()
{
  using Label = Label;
  return Label().size();
}

// a namespace whose own using-directive brings it, before a global one
namespace files
{
  namespace native
  {
    struct Path { int size() const { return 200; } };
  }
  namespace wrapped
  {
    using namespace native;
    using Path = Path;
    inline int total() { return Path().size(); }
  }
}

struct Typedefs
{
  typedef Node::Child Node;
  int total() const { return Node().size(); }
};

int main()
{
  int failed = 0;
  if (geo::Constraints().total() != 10 + 30 + 2 + 40 + 50)
    failed |= 1;
  if (geo::detail::total() != 60 || geo::local() != 60)
    failed |= 2;
  if (Culling::Volume().total() != 21)
    failed |= 4;
  if (Derived().total() != 100)
    failed |= 8;
  if (Drawing().total() != 2000 || titled() != 2000)
    failed |= 16;
  if (files::wrapped::total() != 200)
    failed |= 32;
  if (Typedefs().total() != 3)
    failed |= 64;
  return failed;
}
