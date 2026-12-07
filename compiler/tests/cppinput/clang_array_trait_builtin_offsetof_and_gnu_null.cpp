// cppinput: clang's one-type trait built-ins are kpp's traits too, `__is_array(T)` in a requires clause as Unreal's
// UE_ARRAY_COUNT declares its helper under clang (Templates/UnrealTemplate.h); GCC's and clang's
// `__builtin_offsetof(type, member)` (its STRUCT_OFFSET under clang, here in that macro's expansion) is offsetof, and
// GCC's `__null` (NULL in its stddef.h for C++) is nullptr: the converter left each, "'__is_array' is not declared"
#include <cstddef>

template <typename T>
  requires(__is_array(T))
auto ArrayCountHelper(T& t) -> char (&)[sizeof(t) / sizeof(t[0]) + 1];

#define ARRAY_COUNT(array) (sizeof(ArrayCountHelper(array)) - 1)
#define STRUCT_OFFSET(struc, member) __builtin_offsetof(struc, member)

struct Entry
{
  int kind;
  char name[6];
  double weight;
};

static_assert(__is_array(int[3]) && !__is_array(int*), "array");
static_assert(__is_pointer(int*) && !__is_pointer(int) && __is_integral(long) && !__is_integral(float), "pointer and integral");
static_assert(__is_floating_point(double) && __is_unsigned(unsigned) && __is_signed(int) && !__is_void(int), "arithmetic");

int main()
{
  int values[5] = {};
  Entry entry = {};
  const char* none = __null;
  bool counts = ARRAY_COUNT(values) == 5 && ARRAY_COUNT(entry.name) == 6;
  bool offsets = STRUCT_OFFSET(Entry, name) == 4 && STRUCT_OFFSET(Entry, weight) == 16;
  return counts && offsets && none == nullptr ? 0 : 1;
}
