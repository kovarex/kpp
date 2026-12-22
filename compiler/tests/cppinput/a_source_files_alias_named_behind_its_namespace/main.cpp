#include "other.h"
namespace game::tone { using Domain = Pair<short, 50>; }
using Text = Pair<short, 60>;
int one();
int main()
{
  game::tone::Domain domain;
  if (domain.count + ::Text().count != 110 || game::tone::Permutation().count != 40 || game::tone::permuted() != 40)
    return 10;
  return one();
}
