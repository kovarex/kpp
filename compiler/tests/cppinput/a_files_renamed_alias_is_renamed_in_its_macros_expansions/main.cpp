// cppinput: a type alias that two source files declare (Blender's mallocn_guarded_impl.cc and mallocn_lockfree_impl.cc,
// each with its MemHead and MemHeadAligned) is renamed with its file's name in each, and so in the text of the file's
// macros that name it: MEMNEXT's `offsetof(MemHead, next)` and MEMHEAD_ALIGN_PADDING's `sizeof(MemHeadAligned)`, and
// here a constant's value (HEAD_SIZE) and an operation written out at its uses (BOTH_SIZES). Those kept the name, which
// kpp declares no more ("'MemHead' is not declared", 33 errors of kpp's check of Blender's conversion).
#include <cstddef>

size_t first_padding(size_t alignment);
size_t first_size_through_next(size_t size);
size_t second_padding(size_t alignment);
size_t second_size_through_next(size_t size);
size_t first_both_sizes();
size_t second_both_sizes();

int main()
{
  bool paddings = first_padding(32) == 16 && second_padding(32) == 8;
  bool sizes = first_size_through_next(5) == 5 + 16 && second_size_through_next(7) == 7 + 24;
  bool both = first_both_sizes() == 32 && second_both_sizes() == 48;
  return paddings && sizes && both ? 0 : 1;
}
