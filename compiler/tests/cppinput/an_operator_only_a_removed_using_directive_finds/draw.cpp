// A source file's using-directive goes, and the names it finds are written with their namespace. An operator in an
// expression cannot be: one that no argument finds gets a using-declaration of the file's own where the directive was.
// Blender's gpu_codegen.cc says `using namespace blender::gpu::shader;` for the operator<< of a GPUType there; until
// 2026-12-24 the converted program printed the enumeration's number, without a word (plain.cpp's, which has no directive).
#include "kinds.h"

namespace lib
{
using namespace shader;

int drawn()
{
  Out out;
  out << Line << 3;
  Size a{11}, b{12};
  if (a != b)
    return 1;
  return out.written + (Name() * 2).x;
}
}
