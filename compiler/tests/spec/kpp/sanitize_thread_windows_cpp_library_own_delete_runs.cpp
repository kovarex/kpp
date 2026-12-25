// A library with a heap of its own, whose blocks the C library must never see.
#include <new>

alignas(16) static char heap[1024];
static size_t used;
static int deletes;

void* operator new(size_t size)
{
  void* block = heap + used;
  used += (size + 15) / 16 * 16;
  return block;
}

void operator delete(void*) noexcept { ++deletes; }

struct alignas(64) Aligned
{
  int value;
};

extern "C" int deletesOfItsOwn()
{
  int* volatile first = new int(1);
  int* volatile second = new int[4];
  Aligned* volatile aligned = new Aligned;
  delete first;
  delete[] second;
  delete aligned;
  return deletes;
}
