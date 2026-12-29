// cppinput: a `static` function template that its file only declares and specializes keeps its declaration, private to the file, so that the specializations are its own: another file's template of its name and type is another entity, static or not (blenlib's delaunay test; the declaration was removed for the other file's definition, whose specializations they became, silently, and then the program's, whose specializations the other file's were too, defined twice)
#include <cstdio>
template <typename T>
static double to_double(const T v);
template <>
double to_double<float>(const float v)
{
  return v * 2;
}
template <>
double to_double<double>(const double v)
{
  return v;
}
template <typename T> static T magnitude(const T v);
template <> double magnitude(const double v) { return v < 0 ? -v : v; }
namespace
{
template <typename T> T halved(const T v);
template <> double halved(const double v) { return v / 2; }
}
namespace inner
{
namespace
{
template <typename T> T thirds(const T v);
template <> double thirds(const double v) { return v / 3; }
}
double third(double v) { return thirds(v); }
}
double first(double v)
{
  return to_double(v) * 10 + to_double(1.0f) + magnitude(-v) + halved(v) + inner::third(v);
}
double second(double v);
int main()
{
  const double a = first(1.5), b = second(1.5);
  printf("%g %g\n", a, b);
  return 0;
}
