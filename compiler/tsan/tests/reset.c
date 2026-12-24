// Two resets of the shadow memory, one asked for and one because the runtime's clocks ran out, and the program's memory is
// recorded afresh after each.
#include <stdio.h>
#include <stdlib.h>

void __tsan_flush_memory(void);

#define COUNT 4000000
static int global;
int counter; // (not static: the compiler would drop its stores)

__attribute__((no_sanitize("thread"))) static const unsigned* shadowOf(const void* address)
{
  return (const unsigned*)(((unsigned long long)address & ~0x780000000007ull) * 2 + 0x100000000000ull);
}

__attribute__((no_sanitize("thread"))) static int isRecorded(const void* address)
{
  const unsigned* shadow = shadowOf(address);
  return (shadow[0] | shadow[1] | shadow[2] | shadow[3]) != 0;
}

int main(void)
{
  int* values = malloc(COUNT * sizeof(int));
  for (int i = 0; i < COUNT; ++i)
    values[i] = i;
  global = 1;
  printf("before: %d %d\n", isRecorded(values + COUNT / 2), isRecorded(&global));
  __tsan_flush_memory();
  printf("after: %d %d\n", isRecorded(values + COUNT / 2), isRecorded(&global));

  long long sum = 0;
  for (int i = 0; i < COUNT; ++i)
    sum += values[i];
  global = 2;
  printf("again: %d %d\n", isRecorded(values + COUNT / 2), isRecorded(&global));

  // (256 clocks of 16383 steps, one step each release)
  int resets = 0;
  for (int i = 0; i < 9000000; ++i)
  {
    __atomic_store_n(&counter, i, __ATOMIC_RELEASE);
    if (i % 1000 == 0 && !isRecorded(values + COUNT / 2))
    {
      ++resets;
      values[COUNT / 2] = i;
    }
  }
  printf("clocks ran out: %d\nsum: %lld\n", resets, sum);
  return 0;
}
