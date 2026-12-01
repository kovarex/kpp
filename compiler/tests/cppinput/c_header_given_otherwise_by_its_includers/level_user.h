/* Uses LEVEL, which c.c gives it through wrap.h, as 1, and d.c directly, as 2. */
static int level_plus(int x)
{
  return x + LEVEL;
}
