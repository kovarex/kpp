// cppinput: a macro in capitals whose text is the name of one of the compiler's own functions is written out at its uses: such a
// function has no address, which a constant would hold (Eigen's `#define EIGEN_ALLOCA alloca`, until 2026-12-23
// `const auto EIGEN_ALLOCA = __builtin_alloca;`, whose name the link missed). One of a program's function is a constant.
#include <cstdio>

#define STACK_ALLOC __builtin_alloca
#define EXPECT __builtin_expect
#define COUNT_ONES __builtin_popcount
#define DOUBLE_OF twice

static int twice(int x) { return x * 2; }

static int sum(int count)
{
  int* values = (int*)STACK_ALLOC(sizeof(int) * count);
  for (int i = 0; i < count; ++i)
    values[i] = i * i;
  int total = 0;
  for (int i = 0; i < count; ++i)
    if (EXPECT(values[i] > 2, 1))
      total += values[i];
  return total;
}

int main()
{
  printf("%d %d %d\n", sum(6), COUNT_ONES(255u), DOUBLE_OF(21));
  return 0;
}
