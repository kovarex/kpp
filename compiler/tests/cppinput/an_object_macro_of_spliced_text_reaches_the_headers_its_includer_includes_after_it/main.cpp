#include "core.h"

int main()
{
  Packet packet = {};
  int caught = 0;
  try
  {
    passOn(3);
  }
  catch (int code)
  {
    caught = code;
  }
  int value = 5;
  clear(value);
  bool aligned = alignof(Packet) == 16 && alignedOnTheStack();
  return aligned && sumOfEvenBelowTen(20) == 0 + 2 + 4 + 6 + 8 && caught == 3 && value == 0 && packet.lanes[0] == 0 ? 0 : 1;
}
