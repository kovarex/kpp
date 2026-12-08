// cppinput: a header's lines that its includers preprocess otherwise, declarations inside a namespace block whose name
// is qualified (C++17's nested namespace definition, `namespace blender::ed {`), are top-level declarations, which the
// converted program has for every file, as they are inside `namespace blender { namespace ed {`. The converter read the
// block's braces as a class's or a function's and refused the header (an #include that C++ preprocesses otherwise).
#define WITH_EXTRA
#include "names.h"

int main()
{
  return blender::ed::extra() + blender::ed::always() == 3 ? 0 : 1;
}
