// cppinput: a global initialized by a brace list in parentheses is a variable, as in C++, where no parameter starts
// with a `{`: Blender's grease_pencil_add.cc `static std::array<float3, 175> stroke_positions({float3(-1.281f, 0.0f,
// -0.315f), ...});` and `static constexpr std::array<float, 175> stroke_radii({0.038f, ...});`. Until 2026-12-14 the
// conversion's parse took the parentheses for a function's parameters and lost at the brace, "expected parameter type",
// so the declarations stayed as C++ wrote them, which kpp reads as functions. The list is written `= {...}`, the
// object's own, as C++ takes it (a vector's one element too): `= std::Array<f32, 3>({...})`, the type again, as for
// other arguments, is kpp's error (its braces name no type).
#include <array>
#include <cstdio>
#include <vector>

struct float3
{
  float x, y, z;
  float3(float x, float y, float z) : x(x), y(y), z(z) {}
};

static std::array<float3, 3> stroke_positions({float3(1.0f, 2.0f, 3.0f), float3(4.0f, 5.0f, 6.0f),
                                               float3(7.0f, 8.0f, 9.0f)});
static constexpr std::array<float, 3> stroke_radii({0.5f, 1.0f, 1.5f});
static const std::vector<int> sizes({5});

namespace monkey
{
constexpr std::array<int, 4> offsets({0, 2, 5, 9});
}

int main()
{
  float sum = 0.0f;
  for (const float3 &p : stroke_positions)
    sum += p.x + p.y + p.z;
  int total = 0;
  for (int offset : monkey::offsets)
    total += offset;
  printf("%g %g %d %d %d\n", sum, stroke_radii[2], total, int(sizes.size()), sizes[0]);
  return sum == 45.0f && total == 16 && sizes.size() == 1 && sizes[0] == 5 ? 0 : 1;
}
