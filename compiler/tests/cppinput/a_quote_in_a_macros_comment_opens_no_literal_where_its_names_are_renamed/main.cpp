// cppinput: a quote or an apostrophe in a comment of a macro's text opens no literal where the conversion renames the
// file's names in it (fileRenamesIn: Head, an alias two files declare, HeadOffirst in first.cpp): after `/* it's */` the
// string's words were taken for code, "it's Head" written "it's HeadOffirst", in a constant's value and in an expansion.
#include <cstddef>

size_t first_label_size();
size_t first_label_size_plus(size_t n);
size_t second_head_size();

int main()
{
  if (first_label_size() != 10)
    return 1;
  if (first_label_size_plus(2) != 12)
    return 2;
  if (second_head_size() != sizeof(int))
    return 3;
  return 0;
}
