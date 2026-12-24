#include "keys.h"
namespace store
{
  int hashOf(double value) { return 500 + int(value); }
  int used() { return hashOf(3.0); }
}
int fromOther() { return store::used(); }
