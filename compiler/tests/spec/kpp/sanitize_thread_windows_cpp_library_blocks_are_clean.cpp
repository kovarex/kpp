// A library that gives its blocks back in every way C++ has.
#include <malloc.h>
#include <stdlib.h>

struct Plain
{
  int values[1000];
};

struct alignas(64) Aligned
{
  int values[1008];
};

extern "C" int* makeBlock(int kind)
{
  switch (kind)
  {
    case 0: return (new Plain)->values;
    case 1: return new int[1000];
    case 2: return (new Aligned)->values;
    case 3: return static_cast<int*>(malloc(sizeof(Plain)));
    default: return static_cast<int*>(_aligned_malloc(sizeof(Aligned), 64));
  }
}

extern "C" void dropBlock(int kind, int* block)
{
  switch (kind)
  {
    case 0: delete reinterpret_cast<Plain*>(block); break;
    case 1: delete[] block; break;
    case 2: delete reinterpret_cast<Aligned*>(block); break;
    case 3: free(realloc(block, 40000)); break;
    default: _aligned_free(block); break;
  }
}
