template <typename T>
static double to_double(const T v)
{
  return double(v) * 100;
}
double second(double v)
{
  return to_double(v) + to_double(1.0f);
}
