// cppinput: a macro that is C++'s fallthrough attribute as a compiler spells it (re2's util.h: `#define
// FALLTHROUGH_INTENDED [[clang::fallthrough]]`), in a header: a use of it, `FALLTHROUGH_INTENDED;`, is C++'s
// `[[fallthrough]];`, which kpp writes `fallthrough;`, the last statement of its case, after the block that ends the
// case where the use ends that block (re2's walker-inl.h). The use stayed, a name nothing declares, and a
// `fallthrough;` was added after it.
#include "fallthrough.h"

int classify(int n)
{
  int score = 0;
  switch (n)
  {
    case 1:
      score += 1;
      FALLTHROUGH_INTENDED;
    case 2:
      if (score == 0)
        return 20;
      FALLTHROUGH_INTENDED;
    case 3:
    {
      score += 3;
      FALLTHROUGH_INTENDED;
    }
    default:
      score += 100;
  }
  return score;
}

int main()
{
  return classify(1) == 104 && classify(2) == 20 && classify(3) == 103 && classify(4) == 100 ? 0 : 1;
}
