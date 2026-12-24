// cppinput: a C library's header without an extern "C" of its own, which its C++ includers read inside theirs, one of them in a namespace: its declarations keep C's linkage and stand in an extern "C" block of its own text (Blender's curve_fit_nd.h, whose functions were kpp's, which nothing defines)
#include <cstdio>
#include "sorted.h"

extern "C" {
#include "words.h"
}

int main()
{
  Word word = {4, 2.0f};
  float measured = 0;
  printf("%d %d %d\n", sorted::order("abc", "abd"), sorted::order("b", "a"), word_order("same", "same"));
  printf("%d %d %d\n", word_weight(word, WORD_SHORT), sorted::weighed(7), word_measure(word.length, &measured) + int(measured));
  return 0;
}
