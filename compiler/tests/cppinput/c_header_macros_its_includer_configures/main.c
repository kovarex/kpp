#include "cipher_local.h"

int main(void)
{
  if (plain_round(1, 2, 4) != 7 || plain_mix(7) != 35)
    return 1;
  if (salted_round(1, 2, 4, 8) != 15)
    return 2;
  if (salted_mix(7) != 21)
    return 3;
  return 0;
}
