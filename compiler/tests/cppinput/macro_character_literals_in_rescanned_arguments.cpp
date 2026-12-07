// cppinput: a character literal in an argument of a macro that another macro's expansion calls is one token, as C
// reads it: Blender's ELEM(*ch, ',', ')'), whose VA_NARGS_CALL_OVERLOAD counts its arguments with VA_NARGS_COUNT (until
// 2026-12-07 the rescan split that call's arguments at the `','` and ended it at the `')'`, and wrote
// `_VA_ELEMVA_NARGS_COUNT(*ch, ', ', ') (*ch, ', ', ')')`, which no lexer reads)
#define _VA_NARGS_GLUE(x, y) x y
#define _VA_NARGS_RETURN_COUNT(_1_, _2_, _3_, _4_, _5_, _6_, count, ...) count
#define _VA_NARGS_EXPAND(args) _VA_NARGS_RETURN_COUNT args
#define _VA_NARGS_OVERLOAD_MACRO2(name, count) name##count
#define _VA_NARGS_OVERLOAD_MACRO1(name, count) _VA_NARGS_OVERLOAD_MACRO2(name, count)
#define _VA_NARGS_OVERLOAD_MACRO(name, count) _VA_NARGS_OVERLOAD_MACRO1(name, count)
#define VA_NARGS_COUNT(...) _VA_NARGS_EXPAND((__VA_ARGS__, 6, 5, 4, 3, 2, 1, 0))
#define VA_NARGS_CALL_OVERLOAD(name, ...) _VA_NARGS_GLUE(_VA_NARGS_OVERLOAD_MACRO(name, VA_NARGS_COUNT(__VA_ARGS__)), (__VA_ARGS__))
#define _VA_ELEM2(v, a) ((v) == (a))
#define _VA_ELEM3(v, a, b) (_VA_ELEM2(v, a) || _VA_ELEM2(v, b))
#define ELEM(...) VA_NARGS_CALL_OVERLOAD(_VA_ELEM, __VA_ARGS__)

int main()
{
  const char *text = "a,b)";
  int found = 0;
  for (const char *ch = text; *ch; ch++)
    found += ELEM(*ch, ',', ')') ? 1 : 0;
  int plain = ELEM(found, 1, 2) ? 1 : 0;
  return found == 2 && plain == 1 ? 0 : 1;
}
