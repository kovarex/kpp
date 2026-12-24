// `--ext .cpp,.h,` (an empty extension at its end) takes the files without one too: Eigen's `Core`, which includes its parts.
// From 2026-12-22's faster listing on, kpp left them out on Linux and macOS without a word, and what they declare with them.
#include "shapes/Shapes"

#include <cstdio>

int main()
{
  shapes::Box box{3, 4};
  printf("%d %d\n", shapes::area(box), shapes::sides);
  return 0;
}
