#include <algorithm>
using namespace std;
struct Color { float r = 1, g = 3, b = 2; };
float largest(const Color& c)
{
  return max(c.r, max(c.g, c.b));
}
float widest(float x);
int main() { return largest(Color()) == 3 && widest(2) == 3 && widest(4) == 4 ? 0 : 1; }
