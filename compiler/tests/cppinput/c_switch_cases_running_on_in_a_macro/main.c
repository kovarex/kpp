/* A header macro's switch, written out where the macro is used, whose cases run on into the next as C's do: OpenSSL's
   crypto/bf/bf_local.h has `#define n2ln(c,l1,l2,n) { c+=n; l1=l2=0; switch (n) { case 8: l2 =((unsigned
   long)(*(--(c)))); case 7: l2|=((unsigned long)(*(--(c))))<< 8; ... } }`, which reads the last 1 to 8 bytes of a
   block, BF_cbc_encrypt's last partial block (des_local.h and idea_local.h have its kin). kpp's switch has no implicit
   fallthrough, and the conversion wrote the expansion's cases as they were, so case 8 read one byte: bftest's and
   destest's CBC known answers differed in their last block (until 2026-12-08). The conversion now writes `fallthrough;`
   where a case of an expansion runs on into the next, and none after a case that ends with a break, a return or a
   block that ends so. */
#include "bf_local.h"

static unsigned long load(const unsigned char *bytes, int n, unsigned long *high)
{
  const unsigned char *c = bytes;
  unsigned long l1, l2;
  n2ln(c, l1, l2, n);
  *high = l2;
  return l1;
}

static int classify(int x)
{
  int out = 0;
  CLASSIFY(x, out);
  return out;
}

int main(void)
{
  const unsigned char bytes[8] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
  unsigned long high = 0;
  unsigned long low = load(bytes, 8, &high);
  if (low != 0x11223344UL || high != 0x55667788UL)
    return 1;
  low = load(bytes, 5, &high);
  if (low != 0x11223344UL || high != 0x55000000UL)
    return 2;
  low = load(bytes, 3, &high);
  if (low != 0x11223300UL || high != 0)
    return 3;
  if (classify(0) != 10 || classify(1) != 11 || classify(2) != 13 || classify(3) != 1 || classify(4) != 40 || classify(7) != -1)
    return 4;
  if (classify(5) != 56 || classify(6) != 6)
    return 5;
  return 0;
}
