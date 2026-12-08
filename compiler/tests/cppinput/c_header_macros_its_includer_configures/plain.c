#include "cipher_local.h"

unsigned plain_round(unsigned l, unsigned r, unsigned s)
{
  ROUND(l, r, s, 0);
  return l;
}

unsigned plain_mix(unsigned x)
{
  return MIX(x);
}
