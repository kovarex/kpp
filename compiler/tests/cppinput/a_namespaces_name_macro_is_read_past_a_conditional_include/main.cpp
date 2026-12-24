#include "api.h"
namespace LIB_NAMESPACE
{
int run() { return cornersOf(Shape{3}); }
}
int main()
{
  return LIB_NAMESPACE::run() == 13 ? 0 : 1;
}
