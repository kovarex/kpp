// cppinput: an assert where an expression stands: kpp's is a statement, so the converter writes a lambda that asserts, called there. Until 2026-12-24 only
// one that a macro's expansion brought was written so. One of the file's own text stayed, which kpp refuses: a comma expression's, a for's step's, a
// conditional's; and so did one in a macro's comma expression that gives a named cast its parentheses, which is written out for the parse (Blender's
// `static_cast<float *> BM_ELEM_CD_GET_VOID_P(v, offset)`). An assert that is a statement stays one.
#include <cassert>
#include <cstdio>

#define CHECKED(v) (assert(v > 0), v)
#define ALSO_CHECKED(a) assert(a)
#define AT(p, offset) (assert(offset != -1), (void *)((char *)(p) + (offset)))
#define ALSO_AT(p, offset) (ALSO_CHECKED(offset != -1), (void *)((char *)(p) + (offset)))

static int sum(char *p, int at)
{
  int *a = static_cast<int *> AT(p, at);
  int *b = static_cast<int *>(AT(p, at));
  int *c = (int *)AT(p, at);
  int *d = static_cast<int *> ALSO_AT(p, at);
  return *a + *b + *c + *d;
}

static int plain(int x)
{
  int y = (assert(x > 0), x);
  int z = x > 1 ? (assert(x > 0), 1) : 2;
  for (int i = (assert(x > 0), 0); i < 2; assert(i < 2), i++)
    y += i;
  (assert(x > 0), y)++;
  assert(x > 0), y++;
  x > 1 ? assert(y > 0) : assert(y < 0);
  if (x)
    assert(x > 0);
  else
    assert(x == 0);
  switch (x) {
    case 4: assert(y == 7);
      break;
    default: assert(y > x);
  }
  return y + z + CHECKED(x);
}

int main()
{
  int values[2] = {1, 2};
  printf("%d %d\n", sum((char *)values, 4), plain(4));
  return 0;
}
