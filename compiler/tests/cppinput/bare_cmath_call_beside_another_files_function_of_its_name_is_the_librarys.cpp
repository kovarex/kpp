// A bare call of a function <cmath> or <cstdlib> declares, `abs(-3)`, is written std::abs, unless the program declares
// a function of the name in a namespace around the call, which C++ calls (bare_call_of_a_program_function_named_as_cmath);
// and that only where the file's translation unit declares it, as C++ sees no other. other.cpp's lib::gpu::abs and
// lib::gpu::sqrt kept this file's calls bare, and kpp, which sees every file's names, called them: its program returned
// 1 where C++'s returns 0, without a word.
#include <cmath>
#include <cstdlib>

namespace lib::gpu {
int Distance()
{
  return abs(-3);
}

double Root()
{
  return sqrt(16.0);
}
}  // namespace lib::gpu

int main()
{
  return lib::gpu::Distance() == 3 && lib::gpu::Root() == 4.0 ? 0 : 1;
}
