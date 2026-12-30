/* An if, an else or a loop without braces whose statement is an #if group that differs by platform: the merge of the
   platforms' conversions chooses it in braces, as its choice is several `if constexpr` statements, of which the if would
   have the first alone (the second ran whether the condition held or not). A second statement of the group is after the if,
   and where one platform has no statement in the group the if's is the one after it. */
static int total = 0;

static void add(int n) { total += n; }

static void inAnIf(int n)
{
  if (n > 0)
#ifdef _WIN32
    add(1);
#else
    add(n > 0);
#endif
}

static void inAnElse(int n)
{
  if (n > 0)
    add(10);
  else
#if defined(_WIN32)
    add(20);
#elif defined(__FreeBSD__)
    add(19 + 1);
#else
    add(18 + 2);
#endif
}

static void inLoops(int n)
{
  int i;
  for (i = 0; i < n; ++i)
#ifdef _WIN32
    add(100);
#else
    add(50 + 50);
#endif
  while (n > 0)
#ifdef _WIN32
    n -= 1;
#else
    --n;
#endif
  do
#ifdef _WIN32
    add(1000);
#else
    add(500 + 500);
#endif
  while (total < 0);
}

static void inAnIfThatAnElseFollows(int n)
{
  if (n > 0)
#ifdef _WIN32
    add(1);
#else
    if (n > 5) add(1); else add(2 - 1);
#endif
  else
    add(3);
}

static void inAGroupOfAnother(int n)
{
  if (n > 0)
#if defined(_WIN32) || defined(__linux__) || defined(__FreeBSD__)
#ifdef _WIN32
    add(7);
#else
    add(6 + 1);
#endif
#endif
}

static void inBraces(int n)
{
  if (n > 0)
#ifdef _WIN32
  {
    add(1);
    add(2);
  }
#else
  {
    add(3);
  }
#endif
}

static void withAStatementAfterIt(int n)
{
  if (n > 0)
#ifdef _WIN32
    add(1); add(2);
#else
    add(3 - 2);
    add(1 + 1);
#endif
}

static void ofOnePlatform(int n)
{
  if (n > 0)
#ifdef _WIN32
    add(4);
#endif
    add(5);
#ifdef _WIN32
  add(n > 0 ? -4 : -5);
#endif
}

static int sumOf(void (*function)(int), int n)
{
  total = 0;
  function(n);
  return total;
}

int main(void)
{
  if (sumOf(inAnIf, 0) != 0 || sumOf(inAnIf, 1) != 1)
    return 1;
  if (sumOf(inAnElse, 0) != 20 || sumOf(inAnElse, 1) != 10)
    return 2;
  if (sumOf(inLoops, 0) != 1000 || sumOf(inLoops, 3) != 1300)
    return 3;
  if (sumOf(inAnIfThatAnElseFollows, 0) != 3 || sumOf(inAnIfThatAnElseFollows, 1) != 1)
    return 4;
  if (sumOf(inAGroupOfAnother, 0) != 0 || sumOf(inAGroupOfAnother, 1) != 7)
    return 5;
  if (sumOf(withAStatementAfterIt, 0) != 2 || sumOf(withAStatementAfterIt, 1) != 3)
    return 6;
  if (sumOf(inBraces, 0) != 0 || sumOf(inBraces, 1) != 3)
    return 7;
  return sumOf(ofOnePlatform, 0) == 0 && sumOf(ofOnePlatform, 1) == 5 ? 0 : 8;
}
