// cppinput: std's variable template before an operator, where the program declares one of its name too (Blender's
// `std::abs(std::numbers::pi_v<float> - angle)` with ceres' constants.h, `inline constexpr T pi_v(3.14...);`): its
// value is written in parentheses, both of them. The first went with the rewrite of `std::numbers` to std::Numbers:
// `std::Numbers::pi_v<f32>) - angle`, which no file parsed.
#include <numbers>

namespace solver
{
template <typename T>
inline constexpr T pi_v(3.141592653589793);
}

static float absolute(float v) { return v < 0 ? -v : v; }

static bool isStraight(float angle)
{
  return absolute(angle) < 0.001f || absolute(std::numbers::pi_v<float> - angle) < 0.001f;
}

static float turns(float angle) { return -std::numbers::pi_v<float> * 2.0f + angle; }

static double both() { return solver::pi_v<double> - std::numbers::pi_v<double>; }

int main()
{
  if (!isStraight(3.14159265f) || isStraight(1.0f) || !isStraight(0.0f))
    return 1;
  if (absolute(turns(6.2831853f)) > 0.001f)
    return 2;
  return both() == 0.0 ? 0 : 3;
}
