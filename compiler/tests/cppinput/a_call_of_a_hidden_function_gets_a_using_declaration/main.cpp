// A bare call whose argument's type is a template's: C++ finds the function in a namespace farther out, and others by the
// argument where the template is instantiated. kpp found before it, silently, another file's function of a namespace nearer
// to the call, which no file of the call's translation unit declares, or one beside it through another file's
// using-directive. A using-declaration in the call's block names the function that C++ finds, and leaves the argument's.
#include "text.h"
int others();
static_assert(base::lib::Parted<Text> && base::lib::Parted<own::Word> && !base::lib::Parted<int>);
int main()
{
  using namespace base::lib;
  Text text{3};
  own::Word word{4};
  if (twice(text) != 6 || twice(word) != 28 || twice(&word) != 2)
    return 1;
  if (once(text) != 3 || once(word) != 14)
    return 2;
  if (both(text) != 10 || both(word) != 33)
    return 3;
  if (Holder<Text>{text}.length() != 3 || Holder<own::Word>{word}.length() != 14)
    return 4;
  if (Holder<Text>{text}.choose(1) != 3 || Holder<own::Word>{word}.choose(2) != 16)
    return 5;
  if (inner(text) != 6 || inner(word) != 28)
    return 6;
  if (wide(own::Line{{5}, 6}) != 7 || wide(word) != 24)
    return 7;
  if (known(text) != 3 || local(text) != 53 || Member<Text>().length(text) != 63)
    return 8;
  if (friendly(Page{3}) != 33)
    return 9;
  return others() == 600 ? 0 : 10;
}
