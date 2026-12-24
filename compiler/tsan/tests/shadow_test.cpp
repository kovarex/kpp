// The runtime's layout, and a reset while other threads touch the shadow memory.
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#define NOMINMAX
#include <windows.h>
#include <stdio.h>

#include "shadow.h"
#include "tsan_platform.h"

using namespace __tsan;

static int failures = 0;

static void expect(bool condition, const char* what, uptr address)
{
  if (condition)
    return;
  ++failures;
  printf("FAILED: %s, 0x%llx\n", what, address);
}

// Each shadow address is the image of one address of the program at most: an address comes back from its shadow.
static void checkLayout()
{
  const uptr ranges[][2] = {{LoAppMemBeg(), LoAppMemEnd()}, {HiAppMemBeg(), HiAppMemEnd()}};
  for (const auto& [begin, end] : ranges)
  {
    uptr previousMeta = 0;
    for (uptr address = begin; address < end; address = address < end - 8 ? Min(address + 0x3ffff008, end - 8) : end)
    {
      const uptr shadow = reinterpret_cast<uptr>(MemToShadow(address));
      const uptr meta = reinterpret_cast<uptr>(MemToMeta(address));
      expect(IsAppMem(address) && !IsOutsideLayout(address), "the program's", address);
      expect(shadow >= ShadowBeg() && shadow + 16 <= ShadowEnd(), "shadow in its range", address);
      expect(meta >= MetaShadowBeg() && meta + 4 <= MetaShadowEnd(), "meta shadow in its range", address);
      expect(ShadowToMem(MemToShadow(address)) == address, "back from the shadow", address);
      expect(RestoreAddr(CompressAddr(address)) == address, "back from its compressed form", address);
      expect(meta > previousMeta, "meta shadow in order", address);
      previousMeta = meta;
    }
  }
  const uptr lowMetaEnd = reinterpret_cast<uptr>(MemToMeta(LoAppMemEnd() - 8));
  expect(lowMetaEnd < reinterpret_cast<uptr>(MemToMeta(HiAppMemBeg())), "meta shadows apart", lowMetaEnd);
  const uptr outside[] = {LoAppMemEnd(), HiAppMemBeg() - 1};
  for (uptr address : outside)
    expect(!IsAppMem(address) && IsOutsideLayout(address), "not the program's", address);
}

static volatile LONG stop = 0;
static volatile LONG64 touches = 0;

static DWORD WINAPI touch(void* seed)
{
  LONG64 count = 0;
  for (u32 random = 1 + static_cast<u32>(reinterpret_cast<uptr>(seed)); !stop; ++count)
  {
    random = random * 1664525 + 1013904223;
    *reinterpret_cast<volatile u32*>(MemToShadow(0x30000000000 + (random & 0x7fffff8))) = random;
  }
  InterlockedAdd64(&touches, count);
  return 0;
}

static void checkResetWhileTouched()
{
  HANDLE threads[8];
  for (uptr i = 0; i < 8; ++i)
    threads[i] = CreateThread(nullptr, 0, touch, reinterpret_cast<void*>(i), 0, nullptr);
  for (int i = 0; i < 200; ++i)
  {
    ResetShadowMemory();
    Sleep(1);
  }
  stop = 1;
  WaitForMultipleObjects(8, threads, TRUE, INFINITE);
  expect(touches > 0, "touches", touches);
  ResetShadowMemory();
  for (uptr offset = 0; offset < 0x8000000; offset += 4096)
    expect(*MemToShadow(0x30000000000 + offset) == RawShadow(0), "zero after a reset", offset);
}

int main()
{
  checkLayout();
  checkResetWhileTouched();
  if (!failures)
    printf("layout and reset are right\n");
  return failures != 0;
}
