/* A system header's object-like macros that are calls of functions or members' paths, which the library's code names:
   glibc's signal.h `#define SIGRTMIN (__libc_current_sigrtmin ())`, from which SDL3's evdev keyboard code counts the
   signals it may take (`for (i = SIGRTMIN + 2; i <= SIGRTMAX; ++i)`), and linux/input.h's `#define input_event_sec
   time.tv_sec`, which its evdev code reads as `event->input_event_sec`. Written out where the code names them, after
   `.` and `->` too, as C expands them, as the library's system-macros-PLATFORM.txt has them (system-macros.py lists
   those the code names): kpp's C import declares no constant of a call, whose value C takes at each use, and a
   member's path is no name. But errno, which the conversion writes as kpp's on every platform, and a call of a
   compiler's builtin (glibc's `#define INFINITY (__builtin_inff ())`), which kpp's clib declares (the #if here tests
   both, so that the case's system headers have them). (The test machines have no linux/input.h: its sample_sec and
   sample_usec are given to stddef.h in the case's system headers, of a struct of the case's own.) They were names
   nothing declares, kept as written. */
#include <stddef.h>
#include <errno.h>
#include <math.h>
#if defined(__linux__)
#include <signal.h>
#endif

struct moment
{
  long tv_sec;
  long tv_usec;
};

struct sample
{
  struct moment time;
  int value;
};

static long elapsed(const struct sample *first, const struct sample *last)
{
  return (last->sample_sec - first->sample_sec) * 1000000 + (last->sample_usec - first->sample_usec);
}

int main(void)
{
  struct sample first = {{3, 250}, 1};
  struct sample last = {{5, 100}, 2};
  last.sample_usec += 50;
  if (elapsed(&first, &last) != 1999900 || last.time.tv_usec != 150)
    return 1;
#if defined(errno) && defined(INFINITY)
  errno = 0;
  if (errno != 0 || !(INFINITY > 1e308))
    return 2;
#endif
#if defined(__linux__)
  {
    int count = 0;
    for (int i = SIGRTMIN + 2; i <= SIGRTMAX; ++i)
      ++count;
    if (SIGRTMIN < 32 || count != SIGRTMAX - SIGRTMIN - 1)
      return 3;
  }
#endif
  return 0;
}
