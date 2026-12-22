#include <cstdio>
#include "core.h"

struct Counted
{
  static int alive;
  int value;
  Counted(int v) : value(v) { ++alive; }
  Counted(const Counted& other) : value(other.value)
  {
    if (value == 3)
      throw 42;
    ++alive;
  }
  ~Counted() { --alive; }
};
int Counted::alive = 0;

int main()
{
  Counted from[3] = {1, 2, 3};
  alignas(Counted) char room[sizeof(Counted) * 3];
  int caught = 0;
  try
  {
    lib::copyAll(reinterpret_cast<Counted*>(room), from, 3);
  }
  catch (int e)
  {
    caught = e;
  }
  int thrown = 0;
  try
  {
    lib::checked(-5);
  }
  catch (int e)
  {
    thrown = e;
  }
  printf("%d %d %d %d %d\n", caught, Counted::alive, lib::checked(4), thrown, lib::after());
  return 0;
}
