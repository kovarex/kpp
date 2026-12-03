/* GCC's attributes on lines of their own before a declaration, as SDL3's SDL_stretch.c writes `#ifdef __clang__
   __attribute__((noinline)) #endif static void get_scaler_datas(...)`. The `private` written for the `static` goes
   before them where they are just above it, and after them where a preprocessor line stands between, which kpp
   reads as C++ reads attributes before `static`, the declaration's (the parse said "expected a declaration"). A
   forward declaration that goes takes its attributes with it, those just above it and those apart from it by a
   blank line, a comment or a preprocessor line, which stayed and were the next declaration's. */
#include <stdlib.h>

#ifdef __clang__
__attribute__((noinline))
#endif
static int first(int x)
{
  return x + 1;
}

__attribute__((noinline)) static int second(int x)
{
  return x + 2;
}

__attribute__((noinline))
static int third(int x)
{
  return x + 3;
}

__attribute__((noreturn))
static void fail(int code);

#ifdef __clang__
__attribute__((noreturn))
#endif
static void stop(void);

__attribute__((noreturn))
// a comment between
static void halt(void);

__attribute__((noinline)) __attribute__((cold))

static int fifth(int x);

static int fourth(int x)
{
  return x + 4;
}

int main(void)
{
  if (first(1) + second(1) + third(1) + fourth(1) != 14)
    fail(1);
  if (fourth(0) != 4)
    stop();
  if (third(0) != 3)
    halt();
  return fifth(5) == 5 ? 0 : 4;
}

static void fail(int code)
{
  exit(code);
}

static void stop(void)
{
  exit(2);
}

static void halt(void)
{
  exit(3);
}

static int fifth(int x)
{
  return x;
}
