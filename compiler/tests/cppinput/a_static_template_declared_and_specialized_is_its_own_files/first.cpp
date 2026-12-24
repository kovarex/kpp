// cppinput: a `static` function template that its file only declares and specializes keeps its declaration, so that the specializations are its own: another file's template of its name and type is another entity (blenlib's delaunay test; the declaration was removed for the other file's definition, whose specializations they became, silently)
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
double first(double v)
{
  return to_double(v) * 10 + to_double(1.0f);
}
double second(double v);
int main()
{
  const double a = first(1.5), b = second(1.5);
  printf("%g %g\n", a, b);
  return 0;
}
