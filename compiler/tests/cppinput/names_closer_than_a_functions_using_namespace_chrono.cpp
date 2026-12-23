// cppinput: a name of std::chrono's in a function that says `using namespace std::chrono;` is the function's parameter, a
// local, its class's member or its namespace's own where one of them has the name, which C++ finds first, and std::chrono's
// otherwise. Blender's timeit.cc, `static void format_duration(Nanoseconds duration)` with the directive first in its body,
// was written with std::Duration for each use of the parameter ("taking the address of Duration"); only a local that the
// body declares was left.
#include <chrono>
#include <cstdio>

static long long count_of(std::chrono::nanoseconds duration)
{
  using namespace std::chrono;
  if (duration < microseconds(100))
    return duration.count();
  int hours = 3;
  return duration_cast<microseconds>(duration).count() * 10 + hours;
}

struct Shift
{
  int days;
  long long length() const
  {
    using namespace std::chrono;
    return duration_cast<minutes>(hours(days * 24)).count();
  }
};

namespace clocks {
struct seconds
{
  int v;
};
static long long both(int minutes)
{
  using namespace std::chrono;
  return seconds{minutes}.v + duration_cast<milliseconds>(microseconds(5000)).count();
}
}

int main()
{
  using namespace std::chrono_literals;
  printf("%lld %lld %lld %lld\n", count_of(40ns), count_of(3ms), Shift{2}.length(), clocks::both(7));
  return 0;
}
