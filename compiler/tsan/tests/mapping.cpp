// The regions of the runtime's own allocator, mapped while other threads take every address that gets free. With an
// argument: the system refuses the allocator the memory for a block, which it asks for while it holds its lock.
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <stdio.h>

#include "sanitizer_common/sanitizer_allocator_internal.h"
#include "sanitizer_common/sanitizer_common.h"
#include "tsan_interface.h"

using namespace __sanitizer;

static const uptr REGION = 1 << 20;
static volatile LONG stop = 0;
static volatile LONG wrong = 0;

// Never leaves one, so there is no free address below the one another thread has just left: the next reservation gets that.
static DWORD WINAPI takeAddresses(void*)
{
  while (!stop)
    VirtualAlloc(nullptr, REGION / 2, MEM_RESERVE, PAGE_NOACCESS);
  return 0;
}

static DWORD WINAPI takeRegions(void*)
{
  for (int i = 0; i < 200; ++i)
  {
    char* region = static_cast<char*>(MmapAlignedOrDieOnFatalError(REGION, REGION, "test"));
    if (!region || !IsAligned(reinterpret_cast<uptr>(region), REGION))
    {
      InterlockedIncrement(&wrong);
      continue;
    }
    region[0] = region[REGION - 1] = 1;
    // (the region need not begin its reservation)
    MEMORY_BASIC_INFORMATION information;
    if (!VirtualQuery(region, &information, sizeof(information)) || !VirtualFree(information.AllocationBase, 0, MEM_RELEASE))
      InterlockedIncrement(&wrong);
  }
  return 0;
}

static int runOutOfMemory()
{
  PROCESS_MEMORY_COUNTERS counters;
  if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
    return 2;
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
  // (too little for the block, enough for what a report maps: with nothing left it would end at that)
  limits.ProcessMemoryLimit = counters.PagefileUsage + 32 * REGION;
  HANDLE job = CreateJobObjectW(nullptr, nullptr);
  if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
      !AssignProcessToJobObject(job, GetCurrentProcess()))
    return 3;
  InternalAlloc(64 * REGION);
  return 4;
}

int main(int count, char**)
{
  __tsan_init();
  if (count > 1)
    return runOutOfMemory();
  HANDLE takers[16];
  HANDLE threads[8];
  for (HANDLE& taker : takers)
    taker = CreateThread(nullptr, 0, takeAddresses, nullptr, 0, nullptr);
  for (HANDLE& thread : threads)
    thread = CreateThread(nullptr, 0, takeRegions, nullptr, 0, nullptr);
  WaitForMultipleObjects(8, threads, TRUE, INFINITE);
  stop = 1;
  WaitForMultipleObjects(16, takers, TRUE, INFINITE);
  printf("wrong regions: %ld\n", wrong);
  return wrong != 0;
}
