// cppinput: a macro of the program's that the conversion's parse cannot read where it stands is written out in its
// statement as C++ has it: one of nothing between a function's name and its arguments (Eigen's EIGEN_NOT_A_MACRO), the
// parentheses of a cast's operand (Blender's POINTER_OFFSET) or of a condition, arguments that are nothing, a list of
// functions, an initializer's braces, the parts of a for's head, an enumeration's type, loops that one macro opens and
// another closes (mantaflow's LOOP_NEIGHBORS_BEGIN), the head of a block (abseil's ABSL_INTERNAL_TRY), a list's elements,
// one by a macro that is another's name (Blender's DEF_ICON_SCENE). The constants in it keep their names. Each was a parse error, and its statement converted word by word.
#include <cstdio>

#define COUNT 3
#define NOT_A_MACRO
#define OFFSET(p, n) ((void *)((char *)(p) + (n)))
#define UNLIKELY(x) ((x) != 0)
#define UNPACK3(a) a[0], a[1], a[2]
#define UNPACK3_EX(before, a, after) before a[0] after, before a[1] after, before a[2] after
#define SUM(...) sum3(__VA_ARGS__)
#define TOTAL(x) SUM(x)
#define TEXT(x) #x
#define TEXTS(name, ...) name(TEXT(__VA_ARGS__), ##__VA_ARGS__)
#define KIND_REPR : unsigned char
#define EACH(i, n) int i = 0; i < n; ++i
#define BEGIN_ENTRY(kind) {
#define END_ENTRY }
#define SHADE(name) {#name, {COUNT, 1}},
#define SHADE_LIGHT SHADE
#define UNUSED_FUNCTION(type, name) type name##_unused
#define LOOP_PAIRS_BEGIN(n) \
  for (int i = 0; i < (n); ++i) { \
    for (int j = 0; j < i; ++j) {
#define LOOP_PAIRS_END \
  } \
  }
#define ALWAYS if (true)
#define NEVER else if (false)

typedef enum Kind KIND_REPR { Kind_One, Kind_Two } Kind;

struct Point
{
  float x, y;
};
struct Entry
{
  const char *name;
  int values[2];
};

#define ProcDef(name) \
  static int name##_twice(int value) \
  { \
    return name(value) * 2; \
  } \
  static int name##_more(int value) \
  { \
    return name##_twice(value) + COUNT; \
  }

static int half(int value) { return value / 2; }
static int next(int value) { return value + 1; }
ProcDef(half);
ProcDef(next);

static bool is_nan(float x) { return x != x; }
static bool checked(float x) { return is_nan NOT_A_MACRO(x); }

static int sum3(int a, int b, int c) { return a + b + c; }
static int sum3(const int *a, const int *b, const int *c) { return *a * *b * *c; }

static const Entry entries[] = {
    BEGIN_ENTRY(Kind_One) "one", {1, 2}, END_ENTRY,
    BEGIN_ENTRY(Kind_Two) "two", {3, COUNT}, END_ENTRY,
};

static const Entry shades[] = {
SHADE(red)
SHADE_LIGHT(blue)
SHADE_LIGHT (green)
    {nullptr, {0, 0}},
};

static UNUSED_FUNCTION(int *, first)(int *from)
{
  return from;
}

static int length(const char *text)
{
  int n = 0;
  while (text[n])
    ++n;
  return n;
}
static int length(const char *text, int extra) { return length(text) + extra; }

static int pairs(int n)
{
  int sum = 0;
  LOOP_PAIRS_BEGIN(n)
  if (j != 1)
    sum += i;
  LOOP_PAIRS_END
  if (sum > 100)
    sum = 100;
  LOOP_PAIRS_BEGIN(2) sum += j + 1; LOOP_PAIRS_END
  return sum;
}
static int guarded(int value)
{
  ALWAYS { value += pairs(1); }
  NEVER { value = pairs(value); }
  return value;
}
struct Range
{
  int first, count;
};
static void spend(int *value, Range range) { *value -= range.first + range.count; }
static int spent(int value)
{
  if (value > 0) {
    ALWAYS { spend(&value, Range{value, 1}); }
    NEVER { spend(&value, Range{value, 2}); }
  }
  return value;
}

int main()
{
  float points[2 * COUNT] = {1, 2, 3, 4, 5, 6};
  const float *y = static_cast<const float *> OFFSET(points, COUNT * sizeof(float));
  Point *last = reinterpret_cast<Point *> OFFSET(points, 2 * sizeof(Point)); // (the third)
  int values[COUNT] = {2, 3, 4};
  const int *addresses[COUNT] = {UNPACK3_EX(&, values, )};
  int product = sum3(UNPACK3_EX(&, values, )), total = TOTAL(UNPACK3(values));
  int counted = 0;
  for (EACH(i, COUNT)) {
    if UNLIKELY(values[i] > COUNT)
      counted += 10;
    else
      counted += *addresses[i];
  }
  printf("%d %d %d %d\n", half_more(8), next_more(1), length NOT_A_MACRO(TEXT("a\n" b)), int(sizeof(Kind)));
  return *y == 4 && last->x == 5 && product == 24 && total == 9 && counted == 15 && entries[1].values[1] == COUNT && !checked(1) &&
                 *first_unused(values) == 2 && half_more(8) == 11 && next_more(1) == 7 && length NOT_A_MACRO(TEXT("a\n" b)) == 7 &&
                 sizeof(Kind) == 1 && TEXTS(length) == 0 && TEXTS(length, 12) == 14 && pairs(4) == 10 && guarded(5) == 6 &&
                 spent(1) == -1 && sizeof(shades) == 4 * sizeof(Entry) && shades[2].values[0] == COUNT && length(shades[1].name) == 4 ?
             0 :
             1;
}
