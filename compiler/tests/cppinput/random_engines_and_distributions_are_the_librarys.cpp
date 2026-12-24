// cppinput: <random>'s Mersenne twisters and the uniform, normal and Bernoulli distributions are kpp's library's: std::Mt19937,
// std::Mt19937_64, std::UniformRealDistribution, std::NormalDistribution, std::BernoulliDistribution. (Blender's uuid.cc and
// rand.cc, ceres's random matrices, OpenImageIO's texturesys.cpp: until 2026-12-22 "'std::mt19937' is not declared".)
#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

static uint32_t seed_of_a_run()
{
  std::random_device rd;
  std::mt19937 e{rd()};
  std::uniform_int_distribution<uint32_t> dist;
  return dist(e);
}

static uint64_t next_id()
{
  static std::mt19937_64 rng = []() {
    std::mt19937_64 rng;
    static_assert(std::mt19937_64::min() == 0LL);
    static_assert(std::mt19937_64::max() == 0xffffffffffffffffLL);
    rng.seed(42);
    return rng;
  }();
  return rng();
}

static double filled(std::vector<double>& values, std::mt19937& prng)
{
  std::uniform_real_distribution<double> uniform01(0.0, 1.0);
  std::normal_distribution<double> standard_normal;
  std::bernoulli_distribution visible(0.5);
  double sum = 0;
  for (double& value : values)
  {
    value = visible(prng) ? uniform01(prng) : standard_normal(prng);
    sum += value;
  }
  return sum;
}

int main()
{
  std::mt19937 first;
  first.discard(9999);
  std::mt19937 a(3), b(3);
  std::vector<double> x(100), y(100);
  bool same = filled(x, a) == filled(y, b) && x == y;
  std::vector<int> order = {1, 2, 3, 4, 5};
  std::shuffle(order.begin(), order.end(), a);
  std::shuffle(order.begin(), order.end(), std::default_random_engine(7));
  std::sort(order.begin(), order.end());
  std::uniform_int_distribution<> die{1, 6};
  int thrown = die(a);
  seed_of_a_run();
  return first() == 4123659995u && next_id() == 13930160852258120406ull && same && order[0] == 1 && order[4] == 5 && thrown >= 1 && thrown <= 6 ? 0 : 1;
}
