// A source file's using-directive puts its namespace's names in the namespace around both it and the directive, as
// C++ has it ([namespace.udir] 2), beside that namespace's own names: a translation unit that compiles has one of the
// two only. The converter, which removes the directive and qualifies the names it finds, left bare a name that any
// file of the program declares in that namespace, which kpp then found: Blender's animrig/intern/evaluation_internal.hh
// declares a `blender::Layer` that the grease pencil UI's files never include, where `using namespace
// blender::bke::greasepencil;` finds bke's Layer (anim.h's lib::Layer here, and its lib::Track, a class kpp's program
// took without a word). Such a name stays bare only where the file's translation unit declares it, the file and the
// headers it includes: brush.h's lib::Brush, beside paint_brush.h's lib::paint::Brush. A function's own class of the
// name is closer than either (processor.cc's local `struct Type`, beside metadata's Type). A nested namespace
// definition's block, `namespace lib::ui {`, is lib's too, as C++ has it: the converter took it for lib::ui's only, and
// wrote the Brush there as the directive's, lib::paint::Brush, another file's (its program returned 1 without a word).
#include "paint.h"
#include "brush.h"

namespace lib::ui {
namespace pencil {
using namespace lib::paint;

int Strokes()
{
  Layer layer;
  return layer.strokes;
}

int Size()
{
  Brush brush;
  return brush.size;
}
}  // namespace pencil
}  // namespace lib::ui

namespace lib {
namespace tools {
using namespace lib::paint;

int Strokes()
{
  Layer layer;
  return layer.strokes;
}

int Frames()
{
  Track track;
  return track.frames;
}

int Size()
{
  Brush brush;
  return brush.size;
}

int Local()
{
  struct Track {
    int frames = 8;
  };
  Track track;
  return track.frames;
}
}  // namespace tools
}  // namespace lib

int main()
{
  bool pencil = lib::ui::pencil::Strokes() == 3 && lib::ui::pencil::Size() == 9;
  bool tools = lib::tools::Strokes() == 3 && lib::tools::Frames() == 5 && lib::tools::Size() == 9;
  bool local = lib::tools::Local() == 8;
  return pencil && tools && local ? 0 : 1;
}
