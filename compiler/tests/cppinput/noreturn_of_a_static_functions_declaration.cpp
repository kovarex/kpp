// cppinput: [[noreturn]] on the forward declaration alone of a function whose first word the conversion writes otherwise,
// `static` or a type: the definition has it, so that the function that calls it at its end reaches no end.
#include <cstdio>
#include <cstdlib>

[[noreturn]] static void fail(int code);
[[noreturn]] static int stop(int code);
[[noreturn]] unsigned int leave(int code);

static int half(int n)
{
  if (n % 2 == 0)
    return n / 2;
  fail(n);
}

static int third(int n)
{
  if (n % 3 == 0)
    return n / 3;
  stop(n);
}

static int quarter(int n)
{
  if (n % 4 == 0)
    return n / 4;
  leave(n);
}

static void fail(int code)
{
  printf("fail %d\n", code);
  exit(code);
}

static int stop(int code)
{
  printf("stop %d\n", code);
  exit(code);
}

unsigned int leave(int code)
{
  printf("leave %d\n", code);
  exit(0);
}

int main()
{
  printf("%d %d\n", half(4), third(9));
  return quarter(7);
}
