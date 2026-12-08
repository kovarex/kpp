/* (as ml_kem.c's `static uint16_t reduce_once(uint16_t x)`: this file does not include dsa_local.h, and calls it of an
   int, which converts to the header's unsigned int as well) */
static unsigned short reduce_once(unsigned short x)
{
  return x >= 5 ? (unsigned short)(x - 5) : x;
}

int kem_reduce(unsigned short x)
{
  return reduce_once(x + 1);
}
