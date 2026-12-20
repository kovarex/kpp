// A division whose type the walk of the C++ does not know, given to a class that takes a floating value (a float3 of
// a constructor from one float): Blender's object_transform.cc `return std::accumulate(values.begin(), values.end(),
// float3(0)) / values.size();`, whose std::accumulate a conversion without the library does not know. Its value may be
// the class itself, a float3 divided by a size_t, which no floating type holds: the conversion leaves it as it is.
// (Until 2026-12-20 it was written `float(... / values.size())`, as an integer division converted to float is:
// "copy-initialising float3 from float".) A division of integers for such a class is still written as C++ converts
// it, `float(a / b)`.
#include <cstddef>
#include <numeric>
#include <vector>

struct float3
{
  float3(float v) : x(v), y(v), z(v) {}
  float3(float x, float y, float z) : x(x), y(y), z(z) {}

  float3 operator+(const float3& o) const { return float3(x + o.x, y + o.y, z + o.z); }
  float3 operator/(size_t n) const { return float3(x / n, y / n, z / n); }

  float x, y, z;
};

// (Blender's Span: a size the walk knows)
struct Values
{
  const float3* begin() const { return items; }
  const float3* end() const { return items + 2; }
  size_t size() const { return 2; }

  float3 items[2];
};

static float3 average(const Values& values)
{
  return std::accumulate(values.begin(), values.end(), float3(0)) / values.size();
}

static float3 half(int a)
{
  return a / 2;
}

int main()
{
  Values values{{float3(1, 2, 3), float3(3, 4, 6)}};
  float3 m = average(values);
  if (m.x != 2 || m.y != 3 || m.z != 4.5f)
    return 1;
  if (half(5).x != 2)
    return 2;
  return 0;
}
