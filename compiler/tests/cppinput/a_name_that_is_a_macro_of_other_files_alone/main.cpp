// A name that is a macro in other files of the program alone is what this one declares: `debug` and `pf`, functions' and
// objects' names here (OpenImageIO's strutil.h, quadriflow's flow.hpp), are macros of nothing in trace.cpp and prefetch.h
// (OpenEXR's IexMathFpu.cpp, Bullet's gim_memory.h), and `shared` one of specifier words. The parse passed over each with
// its arguments, "the declaration declares nothing", and the conversion lost the function and the object.
#include "message.h"
#include "trace.h"

#include <cstdio>

struct Flow
{
  int total;
  Flow(int first, int second) : total(first + second) {}
  int run() const { return total; }
};

static int compute(int first, int second)
{
  Flow pf(first, second);
  return pf.run();
}

int main()
{
  int shared = 3;
  debug("a message");
  debug("and one more");
  printf("%d %d %d %d\n", messages(), compute(4, 5), shared, traced(2));
  return 0;
}
