/* Two ends that the merge of several conversions finds (--convert-merge): a statement macro that is nothing in every one of
   them leaves the `;` of its use to the merge, which writes `{}` where an if or an else has it as its statement; and in a
   group of one platform a value in braces ends at its `;`, not at the braces' end (`(struct Pair){1, 2}.second`). Until
   2026-12-24 the first stayed `if (n < 0) ;`, which kpp refuses, and the second was cut in two. */
#define REPORT(...) do {} while (0)

struct Pair
{
  int first;
  int second;
};

static int checked(int n)
{
  if (n < 0) REPORT("negative\n");
  n += 1;
  if (n < 0)
    n = 0;
  else REPORT("positive\n");
  while (--n > 100) REPORT("above\n");
  for (int i = 0; i < 2; ++i)
    REPORT("a step\n");
  REPORT("the end\n");
  return n;
}

static int chosen(int n)
{
#ifdef _WIN32
  static const int more = (struct Pair){1, 2}.second;
  int less = (struct Pair){n, 5}.second;
  n += more + less;
#else
  int more = (struct Pair){n, 7}.second;
  n += more;
#endif
  return n;
}

int main(void) { return checked(205) == 100 && chosen(1) == 8 ? 0 : 1; }
