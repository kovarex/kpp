#include "search.h"
#include <cstdio>
int main()
{
  int length = geo::shapes::counted();
  printf("%d %d %d\n", length, geo::shapes::drawn(), geo::shapes::found(geo::shapes::Search()));
  return 0;
}
