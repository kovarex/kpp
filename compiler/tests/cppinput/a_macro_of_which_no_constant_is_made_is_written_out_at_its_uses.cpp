// cppinput: an object-like macro whose text the converter makes no constant of, a comparison, a `%`, a choice of
// strings, an element of a string, is written out at its uses (until 2026-12-29 a TODO line, each use "not declared").
// So is one for #if lines alone whose text names what no code of the program has, a compiler's macro in most: its
// constant was the error "'__SUNPRO_CC' is not declared". A value of the program's own stays a constant, also where no
// code uses it.
#include <string>
#include <type_traits>
#define LEVEL 3
#define IS_THREE (LEVEL == 3)
#define REST (17 % 5)
#define NOT_THREE (LEVEL != 3)
#define SMALL (LEVEL <= 4)
#define BOTH (IS_THREE && REST == 2)
#define DOUBLED (REST * 2)
#define PARITY (LEVEL & 1 ? "odd" : "even")
#define LETTER ("abc"[1])
#define TEXT_POINTER ((const char*)"abc")
#define BARE LEVEL == 3
#define UNUSED_VALUE (LEVEL + 4)
#define HAS_SUNPRO (__SUNPRO_CC > 0x5100)
#define HAS_THREADS (defined(USE_THREADS) && THREAD_COUNT)
#define HAS_EITHER (HAS_SUNPRO || HAS_THREADS)
#define LIBRARYS_VERSION (SOME_LIBRARYS_MAJOR * 100 + 1)

#if HAS_SUNPRO
static int compiler() { return 1; }
#elif HAS_EITHER
static int compiler() { return 2; }
#else
static int compiler() { return 3; }
#endif
#if LIBRARYS_VERSION > 100
static int library() { return 1; }
#else
static int library() { return 2; }
#endif

template <int Count>
struct Counted
{
  static constexpr int value = Count;
};
enum Kind { First = REST, Second = DOUBLED + 1 };
static_assert(IS_THREE && !NOT_THREE, "three");
static int withDefault(int value = REST) { return value; }
static int picked(int value)
{
  switch (value)
  {
    case REST: return 10;
    case DOUBLED: return 20;
    default: return 30;
  }
}

int main()
{
  int list[REST] = {1, 2};
  bool right = IS_THREE && !NOT_THREE && SMALL && BOTH && REST == 2 && DOUBLED == 4;
  right = right && std::string(PARITY) == "odd" && LETTER == 'b' && std::string(TEXT_POINTER) == "abc" && (BARE);
  right = right && Counted<REST>::value == 2 && Counted<(DOUBLED)>::value == 4 && First == 2 && Second == 5;
  right = right && withDefault() == 2 && picked(2) == 10 && picked(4) == 20 && picked(5) == 30 && list[REST - 1] == 2;
  return right && compiler() == 3 && library() == 2 ? 0 : 1;
}
