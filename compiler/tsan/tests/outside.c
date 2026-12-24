// Memory at an address the layout does not cover: its accesses go on unchecked and are counted.
#include <stdio.h>
#include <string.h>
#include <windows.h>

int main(void)
{
  volatile int* outside = VirtualAlloc((void*)0x050000000000, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  if (!outside)
    return 1;
  outside[0] = 5;
  outside[1] = outside[0] + 1;
  char copy[4096];
  volatile size_t size = sizeof(copy); // (of a known size, the optimizer takes the copy's bytes from the memset)
  memset((void*)(outside + 16), 'a', size);
  memcpy(copy, (void*)(outside + 16), size);
  volatile int* top = VirtualAlloc(0, 65536, MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN, PAGE_READWRITE);
  top[0] = outside[1];
  printf("%d %c\n", top[0], copy[4095]);
  return 0;
}
