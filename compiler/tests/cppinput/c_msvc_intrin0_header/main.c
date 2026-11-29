#include "bits.h"

int main(void)
{
  return highest_bit(1) == 0 && highest_bit(0x00F0) == 7 && highest_bit(0x80000000ul) == 31 ? 0 : 1;
}
