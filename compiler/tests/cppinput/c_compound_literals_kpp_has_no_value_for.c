/* Compound literals the conversion has no `T{...}` for: one whose address is taken, as C's lives to the end of its
   block and kpp's `T{...}` to the end of its full expression, so that the pointer would outlive what it points at; one
   of an array's type, a pointer to which C reads as long as its block runs, too; and one of a builtin type. */
struct Point
{
  int x, y;
};

static int sum(const struct Point *p)
{
  return p->x + p->y;
}

int main(void)
{
  const struct Point *origin = &(struct Point){0, 0};
  int *steps = (int[]){1, 2, 3};
  int scale = (int){2};
  sum(&(struct Point){1, 2});
  return sum(origin) + steps[2] + scale - 5;
}
