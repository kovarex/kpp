/* Each header is converted once, where C reads it with another value at each #include: the conversion's errors name
   the value at two of them. */
int scaled_by_a(int x);
int scaled_by_b(int x);
int area_int(int w, int h);
float area_float(float w, float h);
int c_level(void);
int d_level(void);

int main(void)
{
  if (scaled_by_a(10) != 20 || scaled_by_b(10) != 30)
    return 1;
  if (area_int(2, 3) != 6 || area_float(0.5f, 3.0f) != 1.5f)
    return 2;
  return c_level() == 1 && d_level() == 2 ? 0 : 3;
}
