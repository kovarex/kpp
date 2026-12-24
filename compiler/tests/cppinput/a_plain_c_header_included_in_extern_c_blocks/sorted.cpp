#include "sorted.h"

namespace sorted {

extern "C" {
#include "words.h"
}

int order(const char *left, const char *right)
{
  int found = word_order(left, right);
  return found < 0 ? -1 : found > 0 ? 1 : 0;
}

int weighed(int length)
{
  Word word = {length, 1.5f};
  return word_weight(word, WORD_LONG);
}

}
