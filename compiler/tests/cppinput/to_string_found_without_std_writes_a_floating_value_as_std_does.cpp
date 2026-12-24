// cppinput: a `to_string(x)` without `std::` is the library's where a using-declaration (`using std::to_string;`) or a
// using-directive brings the name, and is converted by its argument's type as `std::to_string(x)` is: C++ writes a
// floating value as C's %f does, six decimals, so it is `std::toString(std::fixed(x, 6))`, and an integer's digits are
// `std::toString(x)`. A `to_string` of the program is its own. Blender's Mantaflow says `using std::to_string;` and
// writes the numbers of its solver's script by it: until 2026-12-24 they were kpp's shortest texts (0.104166664 where
// C++ writes 0.104167), and each smoke simulation differed in its last digits.
#include <cstdio>
#include <string>

using std::string;
using std::to_string;

struct Settings
{
  float dt;
  double scale;
  int count;
  float resolution[3];
};

namespace names
{
struct Id
{
  int value;
};
string to_string(const Id& id) { return "#" + std::to_string(id.value); }
}

string script(const Settings& s, const Settings* p)
{
  double doubled = s.dt * 2;
  return to_string(s.dt) + " " + to_string(p->scale) + " " + to_string(s.count) + " " + to_string(p->resolution[1]) + " " +
         to_string(doubled) + " " + std::to_string(s.dt);
}

string within(float value, unsigned count)
{
  using namespace std;
  return to_string(value) + " " + to_string(count);
}

int main()
{
  Settings s{0.1041666f, 1e-3, 7, {1, 2.5f, 1e9f}};
  puts(script(s, &s).c_str());
  puts(within(1.0f / 3, 7).c_str());
  puts(to_string(names::Id{4}).c_str());
  return 0;
}
