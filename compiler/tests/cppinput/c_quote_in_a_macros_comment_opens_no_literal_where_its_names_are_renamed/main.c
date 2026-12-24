/* cppinput: a quote or an apostrophe in a comment of a C macro's text opens no literal where the conversion renames the
   file's names in its expansion (cStaticRenames: an alias two files declare, GEN_CTX): after `/* it's *` `/` the
   string's words were taken for code, "it's GEN_CTX" written with the name renamed. */
#include <stddef.h>

size_t first_label_size(void);
size_t first_context_size(void);
size_t second_context_size(void);

int main(void)
{
  if (first_label_size() != 13)
    return 1;
  if (first_context_size() != sizeof(int) || second_context_size() != 2 * sizeof(long))
    return 2;
  return 0;
}
