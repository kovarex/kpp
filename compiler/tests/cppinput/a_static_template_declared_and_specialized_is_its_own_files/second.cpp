template <typename T>
static double to_double(const T v)
{
  return double(v) * 100;
}
template <typename T> T magnitude(const T v) { return v; }
template <> double magnitude<double>(const double v) { return v * 1000; }
template <typename T> T halved(const T v) { return v; }
template <> double halved<double>(const double v) { return v * 10000; }
namespace inner
{
template <typename T> T thirds(const T v) { return v; }
template <> double thirds<double>(const double v) { return v * 100000; }
double other(double v) { return thirds(v); }
}
double second(double v)
{
  return to_double(v) + to_double(1.0f) + magnitude(v) + halved(v) + inner::other(v);
}
