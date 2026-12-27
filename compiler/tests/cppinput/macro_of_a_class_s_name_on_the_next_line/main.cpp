#include "returned.hpp"

int main()
{
  Returned<int> r;
  return r.count + r.coeff().value == ROWS_OF_ALL ? 0 : 1;
}
