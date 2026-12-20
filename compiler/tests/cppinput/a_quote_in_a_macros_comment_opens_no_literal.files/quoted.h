// A macro's comment, which the conversion keeps in the text it writes out, with a quote or an apostrophe in it: abseil's
// any_invocable.h, whose `/*The implementation of a conversion-constructor from "f*/` made its "AnyInvocable
// use-after-move" `use-after-std::move`, and whose `/* We checked that this isn't const above */` inside an ABSL_ASSERT
// argument ran the call into the line's second expansion.
#include <type_traits>
#include <utility>
namespace lib
{
using std::decay_t;
using std::move;
}
#define MAKE(NAME)                                            \
  struct NAME                                                 \
  {                                                           \
    using Before = lib::decay_t<int>;                         \
    /*built from "f*/                                         \
    using After = lib::decay_t<int>;                          \
    static const char* text() { return "use-after-move"; }    \
    using Last = lib::decay_t<int>;                           \
  }
namespace lib
{
MAKE(Made);
}
#define CHECK_IT(expr) (decltype((expr) ? void() : void())())
#define TWICE_(NAME)                                          \
  struct NAME                                                 \
  {                                                           \
    static int f()                                            \
    {                                                         \
      CHECK_IT([]() {                                         \
        /* this isn't const */                                \
        return true;                                          \
      }());                                                   \
      return 1;                                               \
    }                                                         \
  }
#define TWICE(A, B) TWICE_(A); TWICE_(B)
TWICE(First, Second);
#define STRINGIZED(x) #x
#define PLUS_ONE(x) /* don't */ (x + 1)
#define TENS(a, b) ((a) * 10 + (b))
#define WRAP(e) e
