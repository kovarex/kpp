// cppinput: an object-like macro of a C++ attribute (Blender's `#define BLI_NO_UNIQUE_ADDRESS [[no_unique_address]]`
// before a data member, `#define ATTR_ALWAYS_INLINE [[gnu::always_inline]]`, Cycles' `#define ccl_attr_maybe_unused
// [[maybe_unused]]`) or of the word constexpr (fast_float's FASTFLOAT_CONSTEXPR14) is written out at its uses, as a macro
// of other specifier words is. Until 2026-12-07 it was left with a TODO, its name standing before the member's type,
// which kpp read as the type: Blender's Array and Vector lost their allocator_ and inline_buffer_ (20,612 uses that
// kpp's check of Blender's conversion could not type).
#define BLI_NO_UNIQUE_ADDRESS [[no_unique_address]]
#define ATTR_ALWAYS_INLINE [[gnu::always_inline]]
#define ccl_attr_maybe_unused [[maybe_unused]]
#define CONSTEXPR14 constexpr

struct Empty
{
};

struct Holder
{
  BLI_NO_UNIQUE_ADDRESS Empty empty_;
  int value_ = 2;
};

ATTR_ALWAYS_INLINE inline int twice(int x)
{
  return 2 * x;
}

CONSTEXPR14 int thrice(int x)
{
  return 3 * x;
}

int main()
{
  ccl_attr_maybe_unused int unused = 0;
  Holder holder;
  return twice(holder.value_) + thrice(1) == 7 ? 0 : 1;
}
