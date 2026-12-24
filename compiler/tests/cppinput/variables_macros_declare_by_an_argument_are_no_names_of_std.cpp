// cppinput: a variable that a macro's text declares by its argument is a local from there on, as C++ sees it: to the end of
// the statement that the text's `for` or `if` controls, or of the block it is in, which another macro may close. A name of
// std's that a `using namespace std;` or a `using std::NAME;` finds is none there: not in the declaration, nor in the loop's
// body, nor through a macro that uses the first; after it, the name is std's again. ThorVG's `INLIST_FOREACH(nodes, pair)
// {...}`, beside its header's `using namespace std;`, was written `for (auto std::Pair = nodes.head; std::Pair; ...)`, an
// "address of Pair" in kpp's check of Blender.
#include <cstdio>
#include <tuple>
#include <utility>
using namespace std;

#define EACH(list, cur) for (auto cur = (list).head; cur; cur = cur->next)
#define EACH_OF_FIRST(cur) \
  /* the first's */ \
  EACH(first, cur)
#define IF_LONG(list, second) if (auto second = (list).head->next)
#define VALUE(type, name) type name = 0
#define WALK_BEGIN(list, cur) { auto cur = (list).head;
#define WALK_END }

struct Node { Node *next; int v; };
struct List { Node *head; };

static int walk(const List &first, const List &second)
{
  int sum = 0;
  EACH(first, pair) {
    sum += pair->v;
  }
  EACH(first, tuple) EACH(second, pair) if (tuple->v == pair->v) sum += 100 * pair->v; else sum += tuple->v;
  EACH_OF_FIRST(pair)
    sum += pair->v * 1000;
  pair<int, int> made(1, 2);
  IF_LONG(first, pair) {
    sum += pair->v;
  }
  else
    sum += 7;
  tuple<int, int> both(3, 4);
  WALK_BEGIN(second, pair)
    sum += pair->v;
  WALK_END
  pair<int, int> after(5, 6);
  VALUE(int, swap);
  swap += made.first + after.second;
  return sum * 10 + swap + get<0>(both);
}

namespace one_name {
static int walk(const List &list)
{
  using std::pair;
  int sum = 0;
  EACH(list, pair)
    sum += pair->v;
  pair<int, int> made(sum, 1);
  return made.first + made.second;
}
}

int main()
{
  Node c{nullptr, 3}, b{nullptr, 5}, a{&b, 2};
  List first{&a}, second{&c};
  int x = 1, y = 2;
  swap(x, y);
  printf("%d %d %d %d\n", walk(first, second), one_name::walk(first), x, y);
  return 0;
}
