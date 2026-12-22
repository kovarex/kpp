// cppinput: `using Row = Row;` in a namespace names the Row around it, since an alias is not in scope in its own type: kpp
// is told so once (`using Row = ::Row;`). Two rules that each wrote the namespace made `::::Row` of it, a parse error (an
// alias in Unreal's TypedElementDataStorage).
struct Row { int size; };
struct Wide { int size; };

namespace store
{
using Row = Row;
typedef Wide Wide;
inline int sizeOf(const Row &r) { return r.size; }
inline int sizeOf(const Wide &w) { return w.size * 10; }

namespace inner
{
struct Cell { int size; };
namespace deep
{
using Cell = Cell;                 // store::inner::Cell
using Row = Row;                   // store's alias, the global one
inline int both(const Cell &c, const Row &r) { return c.size * 100 + r.size; }
}
}
}

int main()
{
  Row r{3};
  Wide w{4};
  if (store::sizeOf(r) != 3 || store::sizeOf(w) != 40)
    return 1;
  return store::inner::deep::both(store::inner::Cell{5}, r) == 503 ? 0 : 2;
}
