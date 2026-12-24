#include "match.h"
static int matchOf(const char* text) { return text[0] - 'a'; }
namespace outer
{
int inner::matchOf(int value) { return value + 1; }
}
int outer::matchOf(const Tag& tag) { return tag.value + ::matchOf("c") + inner::matchOf(1); }
