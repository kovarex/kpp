// A file of an extension that is neither a source's nor a header's, given by --ext, is written only where a file includes it
// in place (in-place-includes.txt): its declarations were left out without a word, and are an error now.
#include "sizes.tables"

int main()
{
  return sizes[1] - 4;
}
