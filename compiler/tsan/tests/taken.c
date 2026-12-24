// Something has an address of the shadow memory before the runtime: the program must not start.
#include <stdio.h>
#include <windows.h>

// (not instrumented: the runtime has not started)
__attribute__((no_sanitize("thread"), disable_sanitizer_instrumentation)) static void NTAPI take(void* module, DWORD reason, void* reserved)
{
  if (reason == DLL_PROCESS_ATTACH)
    VirtualAlloc((void*)0x123400000000, 65536, MEM_RESERVE, PAGE_READWRITE);
}
// (the callbacks run in the order of their sections' names, and the runtime's is .CRT$XLB)
__attribute__((section(".CRT$XLAA"), used)) static const PIMAGE_TLS_CALLBACK entry = take;

int main(void)
{
  printf("started\n");
  return 0;
}
