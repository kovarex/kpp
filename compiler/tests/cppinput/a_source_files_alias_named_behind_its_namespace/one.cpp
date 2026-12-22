// cppinput: an alias of a source file that another file declares too, named behind its namespace's name
// Two source files' aliases of one name at a namespace's scope get their file's name after them in kpp, whose names are the
// program's, and so does one that a header of the same namespace declares, which the file does not read: here Permutation,
// Domain and Text. Named behind their namespace (`tone::Domain`, `game::tone::Domain`, through a namespace alias, a
// using-directive or from the global one, `::Text`) they are the same aliases, in a macro's expansion too; Unreal's
// ConsoleSlateDebugger.cpp names its `using TString = TStringBuilder<64>;` so. Until 2026-12-22 they kept their old name
// there: "not declared", or, silently, the header's.
#include "values.h"
namespace game
{
namespace tone
{
using Domain = Pair<int, 3>;
using Permutation = Domain;
static int take(Domain d) { return d.value + d.count; }
struct Holder
{
  using Domain = Pair<char, 100>;
  Domain own;
};
template<typename T> struct Of
{
  using Domain = Pair<T, 200>;
};
}
struct Shader
{
  using Selected = tone::Domain;
  Selected selected;
  tone::Holder::Domain held;
  tone::Of<int>::Domain made;
};
}
using Text = Pair<long, 7>;
#define COUNT_OF_DOMAIN (game::tone::Domain().count + ::Text().count)
#define COUNT_OF(WHERE) (WHERE::Permutation().count)
#define HELD_COUNT (game::tone::Holder::Domain().count - game::tone::Of<int>::Domain().count)
namespace shades = game::tone;
int one()
{
  game::Shader shader;
  if (shader.selected.count != 3 || shader.held.count != 100 || shader.made.count != 200)
    return 1;
  game::tone::Domain domain;
  ::game::tone::Domain second;
  shades::Domain third;
  if (game::tone::take(domain) != 4 || second.count + third.count != 6)
    return 2;
  ::Text text;
  if (text.count != 7 || sizeof(::Text::Value) != sizeof(long))
    return 3;
  if (COUNT_OF_DOMAIN != 10 || COUNT_OF(game::tone) != 3 || COUNT_OF(shades) != 3 || HELD_COUNT != -100)
    return 4;
  if (int i = 1)
  {
    using game::tone::Domain;
    Domain local[2];
    if (local[i].count != 3)
      return 5;
  }
  using namespace game;
  tone::Permutation fourth;
  return fourth.count == 3 ? 0 : 6;
}
