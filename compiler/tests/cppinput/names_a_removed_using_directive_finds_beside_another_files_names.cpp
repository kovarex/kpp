// A name that a source file's using-directive finds is written qualified by the directive's namespace, unless a
// namespace around it declares the name first; and that only where the file's translation unit, the file and the
// headers it includes, declares it, as C++ sees no other: kpp sees every file's names. Blender's path_templates.cc
// declares a Token in an unnamed namespace of namespace blender (templates.cpp's lib::Token here), which kpp has as
// the program's blender::Token, and gpu_shader_preprocessor.cc, which never includes it, finds lexit's Token through
// `using namespace lexit;` in blender::gpu. The converter left such a name bare where any file of the program declared
// it in a namespace around the use, closer than the directive's level (templates.cpp's lib::gpu::Range: its program
// returned 1 without a word), and qualified a name the directive's namespace declares in another file only, where C++
// finds a global one (templates.cpp's lexer::Width, beside this file's Width).
#include "lexer.h"

int Width()
{
  return 5;
}

namespace lib::gpu {
using namespace lexer;

int Kind()
{
  Token token;
  return token.kind;
}

int Size()
{
  Range range;
  return range.size;
}

int Measure()
{
  return Width();
}
}  // namespace lib::gpu

int main()
{
  return lib::gpu::Kind() == 4 && lib::gpu::Size() == 3 && lib::gpu::Measure() == 5 ? 0 : 1;
}
