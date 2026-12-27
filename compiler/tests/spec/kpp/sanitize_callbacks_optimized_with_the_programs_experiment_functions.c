// The snippet's checker (--sanitize-callbacks __probe_), with the `exp_` variants of its functions too: the ones
// kpp's modules define weak, which these replace.
#include <stddef.h>
#include <string.h>

static unsigned long long stores, experiments;

unsigned long long probeStores(void) { return stores; }
unsigned long long probeExperiments(void) { return experiments; }

#define SIZED(n) \
  void __probe_load##n(void* address) { (void)address; } \
  void __probe_store##n(void* address) { (void)address; ++stores; } \
  void __probe_exp_load##n(void* address, unsigned experiment) { (void)address; (void)experiment; ++experiments; } \
  void __probe_exp_store##n(void* address, unsigned experiment) { (void)address; (void)experiment; ++experiments; }
SIZED(1) SIZED(2) SIZED(4) SIZED(8) SIZED(16)

void __probe_loadN(void* address, size_t size) { (void)address; (void)size; }
void __probe_storeN(void* address, size_t size) { (void)address; (void)size; ++stores; }
void __probe_exp_loadN(void* address, size_t size, unsigned experiment) { (void)address; (void)size; (void)experiment; ++experiments; }
void __probe_exp_storeN(void* address, size_t size, unsigned experiment) { (void)address; (void)size; (void)experiment; ++experiments; }

void* __probe_memcpy(void* to, const void* from, size_t size) { return memcpy(to, from, size); }
void* __probe_memmove(void* to, const void* from, size_t size) { return memmove(to, from, size); }
void* __probe_memset(void* to, int value, size_t size) { ++stores; return memset(to, value, size); }
