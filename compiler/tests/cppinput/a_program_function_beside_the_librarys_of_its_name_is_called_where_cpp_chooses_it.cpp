// cppinput: a bare name that finds functions of the program and of the library at one level (the global one, where `using namespace std;` and the program's directives bring them) is a call of the one that takes the arguments best, as in C++: the library's written with its name in kpp, the program's with its namespace; where a template's argument decides, or for a function's address, both are named by using-declarations in the block. Until 2026-12-29 all of them were the program's function, silently, `sqrt(4.0)` 304 for 2 and `max(1.5, 2.5)` 1002
#include <algorithm>
#include <cmath>
#include <vector>
using namespace std;

namespace units
{
struct Length
{
  double metres;
  Length(double v) : metres(v) {}
};
inline double sqrt(Length v) { return 300 + v.metres; }
inline double abs(Length v) { return 400 + v.metres; }
}
using namespace units;

struct Point
{
  int x, y;
};
int max(int a, int b) { return 1000 + (a > b ? a : b); }
int count(const vector<int>& values, int value)
{
  int result = 500;
  for (int v : values)
    result += v == value;
  return result;
}
double distance(Point a, Point b) { return 700 + (a.x - b.x) + (a.y - b.y); }
void swap(Point& a, Point& b)
{
  Point old = a;
  a = b;
  b = old;
  a.x += 40;
}

template<typename T>
double both(T v)
{
  return sqrt(v) + abs(v);
}

int main()
{
  if (sqrt(4.0) != 2 || sqrt(9) != 3 || abs(-2.5) != 2.5 || abs(-3) != 3)
    return 1;
  if (sqrt(Length(1)) != 301 || abs(Length(2)) != 402)
    return 2;
  if (max(1, 2) != 1002 || max(1.5, 2.5) != 2.5 || max('a', 'b') != 'b')
    return 3;
  vector<int> values = {3, 1, 3, 2};
  if (count(values, 3) != 502 || count(values.begin(), values.end(), 3) != 2)
    return 4;
  Point p{1, 2}, q{5, 7};
  if (distance(q, p) != 709 || distance(values.begin(), values.end()) != 4)
    return 5;
  int a = 1, b = 2;
  swap(p, q);
  swap(a, b);
  if (p.x != 45 || q.x != 1 || a != 2 || b != 1)
    return 6;
  double (*ofNumber)(double) = sqrt;
  double (*ofLength)(Length) = sqrt;
  if (ofNumber(16) != 4 || ofLength(Length(1)) != 301)
    return 7;
  if (both(4.0) != 6 || both(Length(1)) != 702)
    return 8;
  return ::max(1, 2) == 1002 && units::abs(2.0) == 402 ? 0 : 9;
}
