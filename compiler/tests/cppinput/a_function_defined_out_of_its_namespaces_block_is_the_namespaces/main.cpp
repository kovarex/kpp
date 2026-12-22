// A function that a file defines out of its namespace's block, `int outer::matchOf(const Tag& tag) {}` in the global one or
// `int inner::matchOf(int value) {}` in outer's, is a function of the namespace its name says, not of the scope it stands
// at: no overload of the file's static one there, which would be private, and none that a bare call finds there.
#include "match.h"
namespace outer { int calls(); int dependent(); }
int main()
{
  if (outer::matchOf(outer::Tag{1}) != 5 || outer::inner::matchOf(1) != 2)
    return 1;
  return outer::calls() == 101 && outer::dependent() == 102 ? 0 : 2;
}
