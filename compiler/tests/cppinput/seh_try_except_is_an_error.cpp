// MSVC's structured exception handling, which kpp does not have: the conversion refuses it, as a kpp catch (...)
// catches kpp's own exceptions only, not what RaiseException raises (Unreal's SetThreadName, 2026-12-07)
#include <windows.h>

void nameThread(const char* name)
{
  ULONG_PTR info[4] = {0x1000, (ULONG_PTR)name, ULONG_PTR(-1), 0};
  __try
  {
    RaiseException(0x406D1388, 0, 4, info);
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
  }
}

int main()
{
  nameThread("main");
  return 0;
}
