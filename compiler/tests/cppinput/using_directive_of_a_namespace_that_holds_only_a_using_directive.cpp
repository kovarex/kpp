// cppinput: a source file's using-directive of a namespace that declares nothing itself and only names another
// (OpenEXR's `namespace Imf { using namespace Imf_3_4; }`), written in a namespace where another file declares a class,
// an enumerator and a function of the same names: each name is the library's, as in C++, also the first one of a declaration that is
// written private
#include "imagelib.h"

namespace app
{
int screen();

using namespace imagelib;

namespace
{
Header blank()
{
  return Header();
}
}

int image()
{
  Header header = blank();
  return header.size + weight(2) + HALF;
}
}

int main() { return app::image() == 50 && app::screen() == 3200 ? 0 : 1; }
