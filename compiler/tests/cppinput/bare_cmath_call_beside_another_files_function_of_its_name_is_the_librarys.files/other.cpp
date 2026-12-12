namespace lib::gpu {
int abs(int x)
{
  return x + 100;
}

double sqrt(double x)
{
  return x + 100;
}

int Twice()
{
  return abs(1) + int(sqrt(1.0));
}
}  // namespace lib::gpu
