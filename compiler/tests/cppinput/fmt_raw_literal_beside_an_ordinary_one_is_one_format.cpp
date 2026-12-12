// cppinput: a format whose literals are raw ones beside ordinary ones (Blender's gpu_profile_report.hh, `",\n"
// R"({{"name":"{}","ph":"X","ts":{}}})"`) is one format, as {fmt} reads the text C++ joins: the pieces write a raw
// literal's text as an ordinary literal's, escaped. Before, the call stayed as it was, "'fmt' is not declared".
#include <cstdint>
#include <string>

std::string event(const char *name, uint64_t start, int thread_id)
{
  return fmt::format(",\n" R"({{"name":"{}","ts":{},"tid":{}}})", name, start / uint64_t(1000), thread_id);
}

std::string tabbed(int value)
{
  return fmt::format(R"(a\b)" "\t{}" R"x(	"q")x", value);
}

int main()
{
  int failures = 0;
  if (event("draw", 12345, 2) != ",\n{\"name\":\"draw\",\"ts\":12,\"tid\":2}") ++failures;
  if (tabbed(5) != "a\\b\t5\t\"q\"") ++failures;
  return failures;
}
