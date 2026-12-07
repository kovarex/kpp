// cppinput: std::nothrow_t and std::nothrow are the library's std::nothrow_t and std::nothrow, in a replacement of the
// non-throwing operator new and operator delete (Unreal's module boilerplate, Modules/Boilerplate/ModuleBoilerplate.h)
// and in `new (std::nothrow) T`. The converter wrote `nothrow_t` and `nothrow`, "'nothrow_t' is not declared"
// (until 2026-12-07).
#include <cstdlib>
#include <new>

int calls = 0;

void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
  ++calls;
  return std::malloc(size == 0 ? 1 : size);
}

void operator delete(void* p, const std::nothrow_t&) noexcept
{
  std::free(p);
}

int main()
{
  int* value = new (std::nothrow) int(5);
  int result = *value == 5 && calls == 1 ? 0 : 1;
  delete value;
  return result;
}
