// cppinput: a macro's pragma operators of diagnostics (`_Pragma("GCC diagnostic push")`, `_Pragma("clang diagnostic
// ignored ...")`) are left out where it is written out, as a `#pragma` line of them goes: kpp has no warnings to
// silence. Blender's DNA_DEFINE_CXX_METHODS writes `DNA_DEPRECATED_IGNORE(StructName() = default;)` in every DNA
// struct, fast_float its FASTFLOAT_SIMD_DISABLE_WARNINGS around functions (until 2026-12-07 they were written out,
// 1,100 parse errors).
#define IGNORE_DEPRECATED(statement) \
  _Pragma("GCC diagnostic push") \
  _Pragma("GCC diagnostic ignored \"-Wdeprecated-declarations\"") \
  statement \
  _Pragma("GCC diagnostic pop")
#define DISABLE_WARNINGS _Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Wcast-align\"")
#define ENABLE_WARNINGS _Pragma("clang diagnostic pop")

struct Preview
{
  IGNORE_DEPRECATED(Preview() = default;)
  int size = 3;
};

DISABLE_WARNINGS
int twice(int x)
{
  return 2 * x;
}
ENABLE_WARNINGS

int main()
{
  Preview p;
  return twice(p.size) == 6 ? 0 : 1;
}
