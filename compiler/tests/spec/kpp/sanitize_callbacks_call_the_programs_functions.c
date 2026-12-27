// The snippet's checker: the functions its loads, stores and copies call (--sanitize-callbacks __probe_). A C file
// kpp links is not instrumented, so these call nothing back. They count the accesses that touch the watched block.
#include <stddef.h>
#include <string.h>

static const char* watched;
static size_t watchedSize;
static unsigned long long loads, stores;

static void count(const void* address, size_t size, unsigned long long* counter)
{
  const char* at = (const char*)address;
  if (watchedSize && at < watched + watchedSize && at + size > watched)
    ++*counter;
}

void probeWatch(const void* address, unsigned long long size)
{
  watched = (const char*)address;
  watchedSize = (size_t)size;
  loads = stores = 0;
}

unsigned long long probeLoads(void) { return loads; }
unsigned long long probeStores(void) { return stores; }

#define SIZED(n) \
  void __probe_load##n(void* address) { count(address, n, &loads); } \
  void __probe_store##n(void* address) { count(address, n, &stores); }
SIZED(1) SIZED(2) SIZED(4) SIZED(8) SIZED(16)

void __probe_loadN(void* address, size_t size) { count(address, size, &loads); }
void __probe_storeN(void* address, size_t size) { count(address, size, &stores); }

void* __probe_memcpy(void* to, const void* from, size_t size)
{
  count(from, size, &loads);
  count(to, size, &stores);
  return memcpy(to, from, size);
}

void* __probe_memmove(void* to, const void* from, size_t size)
{
  count(from, size, &loads);
  count(to, size, &stores);
  return memmove(to, from, size);
}

void* __probe_memset(void* to, int value, size_t size)
{
  count(to, size, &stores);
  return memset(to, value, size);
}
